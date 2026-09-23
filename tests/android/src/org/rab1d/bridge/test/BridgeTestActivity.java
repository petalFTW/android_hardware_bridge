/* SPDX-License-Identifier: Apache-2.0 */
package org.rab1d.bridge.test;

import android.app.Activity;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioTrack;
import android.media.MediaMetadata;
import android.media.audiofx.AudioEffect;
import android.media.session.MediaSession;
import android.media.session.PlaybackState;
import android.os.Bundle;
import android.os.SystemClock;
import android.util.Log;
import android.widget.TextView;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Arrays;
import java.util.UUID;

// A generic local player fixture: no Spotify integration or controller hooks.
// Low-amplitude generated tones, real MediaSession updates and decoder changes.
public final class BridgeTestActivity extends Activity {
    private volatile boolean stopped;
    private TextView label;
    private void status(String s) { Log.i("BridgeTest", s); runOnUiThread(() -> label.setText(s)); }
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        label = new TextView(this); label.setTextSize(20); setContentView(label);
        new Thread(this::runTest, "BridgeFixture").start();
    }
    @Override public void onDestroy() { stopped = true; super.onDestroy(); }
    private void state(MediaSession s, int state, long position) {
        s.setPlaybackState(new PlaybackState.Builder().setState(state, position,
                state == PlaybackState.STATE_PLAYING ? 1 : 0, SystemClock.elapsedRealtime()).build());
    }
    private void diagnostics(int session) {
        AudioEffect e = null;
        try {
            e = new AudioEffect(AudioEffect.EFFECT_TYPE_NULL,
                UUID.fromString("c105f001-b2d5-4a19-8e77-1c5f0b31a5d5"), -1, session);
            byte[] data = new byte[44];
            int result = e.getParameter(0x42524944 + 13, data);
            int[] values = new int[11];
            ByteBuffer b = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN);
            for (int i = 0; i < values.length; ++i) values[i] = b.getInt();
            Log.i("BridgeTest", "session=" + session + " get=" + result + " diag=" + Arrays.toString(values));
        } catch (Exception ex) { Log.w("BridgeTest", "diagnostics unavailable", ex); }
        finally { if (e != null) e.release(); }
    }
    private void runTest() {
        MediaSession media = new MediaSession(this, "Bridge fixture");
        AudioTrack track = null;
        try {
            media.setActive(true);
            AudioManager am = getSystemService(AudioManager.class);
            int sharedSession = am.generateAudioSessionId();
            boolean reuse = getIntent().getIntExtra("reuse", 0) != 0;
            int gap = Math.max(0, Math.min(3000, getIntent().getIntExtra("gap", 500)));
            int count = Math.max(2, Math.min(20, getIntent().getIntExtra("count", 4)));
            for (int song = 0; song < count && !stopped; ++song) {
                int session = reuse ? sharedSession : am.generateAudioSessionId();
                track = new AudioTrack.Builder().setAudioAttributes(new AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_MEDIA).setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
                        .setAudioFormat(new AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_FLOAT)
                                .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO).setSampleRate(48000).build())
                        .setBufferSizeInBytes(4800 * 8).setSessionId(session).build();
                media.setMetadata(new MediaMetadata.Builder()
                        .putString(MediaMetadata.METADATA_KEY_MEDIA_ID, "bridge-generated-" + song)
                        .putString(MediaMetadata.METADATA_KEY_TITLE, "Generated tone " + song)
                        .putString(MediaMetadata.METADATA_KEY_ARTIST, "Bridge test fixture")
                        .putLong(MediaMetadata.METADATA_KEY_DURATION, 5000).build());
                state(media, PlaybackState.STATE_PLAYING, 0);
                track.play();
                status("Song " + song + " session=" + session + " reuse=" + reuse + " gap=" + gap);
                float[] samples = new float[960];
                double hz = song % 2 == 0 ? 440 : 880;
                for (int block = 0; block < 500 && !stopped; ++block) {
                    for (int f = 0; f < 480; ++f) {
                        float sample = (float)(.12 * Math.sin(2 * Math.PI * hz * (block * 480L + f) / 48000));
                        samples[f * 2] = samples[f * 2 + 1] = sample;
                    }
                    track.write(samples, 0, samples.length, AudioTrack.WRITE_BLOCKING);
                    if (block == 100 || block == 450) diagnostics(session);
                }
                // Wait for queued PCM to drain before marking the natural boundary.
                while (!stopped && track.getPlaybackHeadPosition() < 240000) SystemClock.sleep(10);
                state(media, PlaybackState.STATE_BUFFERING, 5000);
                track.stop(); track.release(); track = null;
                SystemClock.sleep(Math.min(gap, 150));
                diagnostics(session);
                if (gap > 150) SystemClock.sleep(gap - 150);
            }
            state(media, PlaybackState.STATE_PAUSED, 0);
            status("DONE: paused; carrier must disappear and tail must stay silent.");
        } catch (Throwable e) { Log.e("BridgeTest", "FAILED", e); status("FAILED: " + e); }
        finally {
            if (track != null) track.release();
            media.release();
        }
    }
}
