/* SPDX-License-Identifier: Apache-2.0 */
package org.rab1d.bridge

import android.app.Service
import android.content.ComponentName
import android.content.Intent
import android.database.ContentObserver
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioPlaybackConfiguration
import android.media.AudioTrack
import android.media.MediaMetadata
import android.media.audiofx.AudioEffect
import android.media.session.MediaController
import android.media.session.MediaSession
import android.media.session.MediaSessionManager
import android.media.session.PlaybackState
import android.os.Handler
import android.os.HandlerThread
import android.os.IBinder
import android.os.Process
import android.os.SystemClock
import android.provider.Settings
import android.util.Log
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.MessageDigest
import java.security.SecureRandom
import java.util.UUID

class BridgeControllerService : Service() {
    companion object {
        const val TAG = "BridgeController"
        const val KEY_ENABLED = "petal_bridge_enabled"
        const val KEY_FADE_MS = "petal_bridge_fade_ms"
        const val KEY_STYLE = "petal_bridge_style"
        const val KEY_ASK = "petal_bridge_ask"
        const val KEY_PRESERVE_ALBUM = "petal_bridge_preserve_album"
        const val ACTION_SET_AUTOMIX = "org.rab1d.bridge.action.SET_AUTOMIX"
        /** Declares an app that drives BridgeFX itself (it owns its own automix). */
        const val ACTION_OWNER = "org.rab1d.bridge.action.OWNER"
        const val EXTRA_OWNER = "owner"
        const val EXTRA_SESSION = "session"
        const val EXTRA_PACKAGE = "package"
        const val EXTRA_APPROVED = "approved"
        const val KEY_AUTOMIX_PKG = "petal_bridge_automix_pkg"
        const val ACTION_TRANSITION = "org.rab1d.bridge.action.TRANSITION"
        const val EXTRA_DURATION = "duration"
        const val EXTRA_STYLE = "style"
        val EFFECT_TYPE_BRIDGE = UUID.fromString("c105f001-b2d5-4a19-8e77-1c5f0b31a5d5")
        const val PARAM_BASE = 0x42524944
        const val POLL_MS = 100L
    }
    private lateinit var thread: HandlerThread
    private lateinit var handler: Handler
    private lateinit var msm: MediaSessionManager
    private lateinit var audio: AudioManager
    private val component by lazy { ComponentName(this, BridgeControllerService::class.java) }
    private val profiles by lazy { getSharedPreferences("bridge_profiles_v3", MODE_PRIVATE) }
    private var fx: AudioEffect? = null
    private var carrier: AudioTrack? = null
    private var attachedSession = -1
    private var source: MediaController? = null
    private var owner = 0L
    private var approvedPkg: String? = null
    private var lastKey: String? = null
    private var lastPosition = 0L
    private var lastPositionAt = 0L
    private var lastSpeed = 1f
    private var armedKey: String? = null
    private var transitionId = 0
    private var boundaryAt = 0L
    private var boundaryPosition = 0L
    private var boundaryWasReset = false
    private var pendingMetadataKey: String? = null
    private var pendingMetadataAt = 0L
    private var lastAlbum: String? = null
    private var lastAlbumArtist: String? = null
    private var lastTrackNumber = 0L
    private var expectedBoundaryAt = 0L
    private var lastProfileAt = 0L
    private var lastDiagnosticAt = 0L
    private var noAudioSince = 0L
    private var automixOwnerPkg: String? = null
    private var appliedFade = -1
    private var appliedStyle = -1
    private var destroyed = false

    private val poller = object : Runnable {
        override fun run() {
            safePoll()
            if (!destroyed) handler.postDelayed(this, POLL_MS)
        }
    }
    private val callback = object : MediaController.Callback() {
        override fun onMetadataChanged(metadata: MediaMetadata?) { safePoll() }
        override fun onPlaybackStateChanged(state: PlaybackState?) { safePoll() }
        override fun onSessionDestroyed() { detachSource(); safePoll() }
    }
    private val sessionListener = MediaSessionManager.OnActiveSessionsChangedListener { handler.post { safePoll() } }
    private val playbackListener = object : AudioManager.AudioPlaybackCallback() {
        override fun onPlaybackConfigChanged(configs: MutableList<AudioPlaybackConfiguration>?) { safePoll() }
    }
    private val observer = object : ContentObserver(null) {
        override fun onChange(selfChange: Boolean) { handler.post { safePoll() } }
    }
    override fun onBind(intent: Intent?): IBinder? = null
    override fun onCreate() {
        super.onCreate()
        automixOwnerPkg = runCatching {
            Settings.System.getString(contentResolver, KEY_AUTOMIX_PKG)
        }.getOrNull()
        thread = HandlerThread("BridgeController").apply { start() }
        handler = Handler(thread.looper)
        msm = getSystemService(MediaSessionManager::class.java)
        audio = getSystemService(AudioManager::class.java)
        for (key in listOf(KEY_ENABLED, KEY_FADE_MS, KEY_STYLE, KEY_ASK))
            contentResolver.registerContentObserver(Settings.System.getUriFor(key), false, observer)
        msm.addOnActiveSessionsChangedListener(sessionListener, component, handler)
        audio.registerAudioPlaybackCallback(playbackListener, handler)
        handler.post(poller)
        Log.i(TAG, "v3 ready: confirmed boundaries, owner-scoped session handoff")
    }
    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_OWNER) {
            val pkg = intent.getStringExtra(EXTRA_PACKAGE)
            val owner = intent.getBooleanExtra(EXTRA_OWNER, false)
            handler.post {
                automixOwnerPkg = if (owner) pkg else null
                runCatching {
                    Settings.System.putString(
                        contentResolver, KEY_AUTOMIX_PKG, automixOwnerPkg,
                    )
                }
                Log.i(TAG, "automix owner = $automixOwnerPkg")
                safePoll()
            }
        }
        if (intent?.action == ACTION_SET_AUTOMIX) {
            val pkg = intent.getStringExtra(EXTRA_PACKAGE)
            val approved = intent.getBooleanExtra(EXTRA_APPROVED, false)
            handler.post {
                approvedPkg = if (approved) pkg ?: source?.packageName else null
                safePoll()
            }
        }
        return START_STICKY
    }
    override fun onDestroy() {
        contentResolver.unregisterContentObserver(observer)
        msm.removeOnActiveSessionsChangedListener(sessionListener)
        audio.unregisterAudioPlaybackCallback(playbackListener)
        handler.post {
            destroyed = true
            handler.removeCallbacksAndMessages(null)
            detachSource()
            thread.quitSafely()
        }
        super.onDestroy()
    }
    private fun setting(key: String, default: Int) = Settings.System.getInt(contentResolver, key, default)

    // tell systemui a crossfade actually started so it can do the pretty stuff
    private fun announceTransition(fadeMs: Int) {
        val intent = Intent(ACTION_TRANSITION)
            .setPackage("com.android.systemui")
            .putExtra(EXTRA_DURATION, fadeMs)
            // style lets SystemUI keep the prism shimmer for Reverb only; the
            // owner extra is left empty for the ROM bridge, and set to a
            // package by an in-app AutoMix that owns transitions.
            .putExtra(EXTRA_STYLE, setting(KEY_STYLE, 3).coerceIn(0, 3))
        runCatching { sendBroadcast(intent) }
    }

    private fun safePoll() {
        if (destroyed) return
        try { poll() } catch (e: Exception) { Log.w(TAG, "poll failed", e) }
    }
    private fun releaseEffect() {
        // Explicit cancellation prevents old material resurfacing after pause/seek/toggle.
        fx?.let { send(it, 8) }
        carrier?.let { runCatching { it.stop() }; it.release() }
        carrier = null
        fx?.release(); fx = null
        attachedSession = -1
        appliedFade = -1; appliedStyle = -1
        armedKey = null; lastKey = null; lastPositionAt = 0
        boundaryAt = 0; boundaryPosition = 0; expectedBoundaryAt = 0
        boundaryWasReset = false; pendingMetadataKey = null; pendingMetadataAt = 0
        lastAlbum = null; lastAlbumArtist = null; lastTrackNumber = 0
        noAudioSince = 0
    }
    private fun detachSource() {
        releaseEffect()
        source?.unregisterCallback(callback)
        source = null
        owner = 0
    }
    private fun selectSource(current: MediaController) {
        if (source?.sessionToken == current.sessionToken) return
        detachSource()
        source = current
        owner = SecureRandom().nextLong().let { if (it == 0L) 1L else it }
        current.registerCallback(callback, handler)
        Log.i(TAG, "source=${current.packageName}")
    }
    private fun uidForPackage(pkg: String): Int {
        runCatching { packageManager.getApplicationInfo(pkg, 0).uid }
            .getOrNull()?.let { return it }
        // getPackagesForUid is also package-visibility filtered, so this can fail
        // until the ROM grants QUERY_ALL_PACKAGES.
        for (config in audio.activePlaybackConfigurations) {
            val uid = config.clientUid
            if (uid > 0 && packageManager.getPackagesForUid(uid)?.contains(pkg) == true) return uid
        }
        return -1
    }
    private fun sessionFor(uid: Int): Int {
        val configs = audio.activePlaybackConfigurations.filter {
            it.clientUid == uid && it.clientUid != Process.myUid() &&
            it.playerState == AudioPlaybackConfiguration.PLAYER_STATE_STARTED &&
            it.audioAttributes.usage == AudioAttributes.USAGE_MEDIA && it.sessionId > 0
        }
        // Keep the current chain when a decoder preloads another track.
        return configs.firstOrNull { it.sessionId == attachedSession }?.sessionId
            ?: configs.maxByOrNull { it.sessionId }?.sessionId ?: -1
    }
    private fun silentCarrier(session: Int): AudioTrack {
        val frames = 4800
        val track = AudioTrack.Builder()
            .setAudioAttributes(AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
            .setAudioFormat(AudioFormat.Builder().setSampleRate(48000)
                .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
                .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
            .setSessionId(session).setTransferMode(AudioTrack.MODE_STATIC)
            .setBufferSizeInBytes(frames * 4).build()
        try {
            check(track.state == AudioTrack.STATE_NO_STATIC_DATA)
            check(track.write(ShortArray(frames * 2), 0, frames * 2) == frames * 2)
            check(track.setLoopPoints(0, frames, -1) == AudioTrack.SUCCESS)
            return track
        } catch (e: Exception) { track.release(); throw e }
    }
    private fun attach(session: Int): Boolean {
        if (fx != null && session == attachedSession) return true
        var next: AudioEffect? = null
        var clock: AudioTrack? = null
        try {
            // Create the silent clock before attaching, so there is a software mixer chain.
            clock = silentCarrier(session)
            next = AudioEffect(AudioEffect.EFFECT_TYPE_NULL, EFFECT_TYPE_BRIDGE, 0, session)
            check(next.setEnabled(true) == AudioEffect.SUCCESS)
            check(get(next, 13, 11)?.firstOrNull() == 3) { "BridgeFX v3 library required" }
            // Claim shared state BEFORE destroying the old context or its carrier.
            check(send(next, 14, owner.toInt(), (owner ushr 32).toInt()))
            val oldFx = fx
            val oldClock = carrier
            clock.play()
            fx = next; carrier = clock; attachedSession = session
            oldClock?.let { runCatching { it.stop() }; it.release() }
            oldFx?.let { runCatching { it.release() } }
            appliedFade = -1; appliedStyle = -1
            Log.i(TAG, "attached session=$session with silent clock and tail handoff")
            return true
        } catch (e: Exception) {
            Log.w(TAG, "attach session=$session failed", e)
            clock?.release(); next?.release()
            fx?.let { runCatching { send(it, 14, owner.toInt(), (owner ushr 32).toInt()) } }
            return false
        }
    }
    private fun send(effect: AudioEffect, op: Int, vararg values: Int): Boolean {
        val buf = ByteBuffer.allocate((values.size + 1) * 4).order(ByteOrder.LITTLE_ENDIAN)
        buf.putInt(op); values.forEach { buf.putInt(it) }
        val status = effect.setParameter(PARAM_BASE, buf.array())
        if (status != AudioEffect.SUCCESS) Log.w(TAG, "op=$op status=$status")
        return status == AudioEffect.SUCCESS
    }
    private fun send(op: Int, vararg values: Int): Boolean = fx?.let { send(it, op, *values) } ?: false
    private fun get(op: Int, count: Int): IntArray? = fx?.let { get(it, op, count) }
    private fun get(e: AudioEffect, op: Int, count: Int): IntArray? {
        val data = ByteArray(count * 4)
        // AudioEffect.getParameter returns the number of bytes, not SUCCESS (zero).
        if (e.getParameter(PARAM_BASE + op, data) != data.size) return null
        val buf = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN)
        return IntArray(count) { buf.int }
    }
    private fun key(current: MediaController): String? {
        val md = current.metadata ?: return null
        val id = md.getString(MediaMetadata.METADATA_KEY_MEDIA_ID)
        val title = md.getString(MediaMetadata.METADATA_KEY_TITLE)
        if (id.isNullOrBlank() && title.isNullOrBlank()) return null
        val track = BridgeTiming.identity(id, title,
            md.getString(MediaMetadata.METADATA_KEY_ARTIST)) ?: return null
        val identity = current.packageName + "\u0000" + track
        return MessageDigest.getInstance("SHA-256").digest(identity.toByteArray())
            .joinToString("") { "%02x".format(it.toInt() and 255) }
    }
    private fun pushProfile(key: String?) {
        val record = key?.let { profiles.getString("$it:intro", null) }?.split(',') ?: return
        val saved = record.firstOrNull()?.toLongOrNull() ?: return
        if (System.currentTimeMillis() - saved !in 0..(30L * 24 * 60 * 60 * 1000)) return
        val p = record.drop(1).mapNotNull { it.toIntOrNull() }
        if (p.size in 7..8) send(15, *p.toIntArray())
    }
    private fun poll() {
        if (setting(KEY_ENABLED, 0) == 0) { detachSource(); return }
        val sessions = msm.getActiveSessions(component)
        val playing = sessions.filter { it.playbackState?.state == PlaybackState.STATE_PLAYING }
        val current = playing.firstOrNull { it.sessionToken == source?.sessionToken }
            ?: playing.maxByOrNull { it.playbackState?.lastPositionUpdateTime ?: 0 }
            ?: sessions.firstOrNull { it.sessionToken == source?.sessionToken }
        if (current == null) { detachSource(); return }
        // An app that drives BridgeFX itself (queue-owning players like
        // PetalMusic's DJ automix) declares itself in petal_bridge_automix_pkg.
        // Step aside so the shared runtime has exactly one authority: the app
        // plans the transition (arm/boundary/profile) and owns the effect.
        val automixOwner = automixOwnerPkg
            ?: runCatching { Settings.System.getString(contentResolver, KEY_AUTOMIX_PKG) }.getOrNull()
        if (automixOwner == current.packageName) {
            if (source != null || fx != null) {
                Log.i(TAG, "deferring BridgeFX to automix owner ${current.packageName}")
            }
            detachSource()
            return
        }
        selectSource(current)
        if (setting(KEY_ASK, 0) != 0 && approvedPkg != current.packageName) { releaseEffect(); return }
        val ps = current.playbackState ?: return
        val now = SystemClock.elapsedRealtime()
        val playingNow = ps.state == PlaybackState.STATE_PLAYING
        val buffering = ps.state == PlaybackState.STATE_BUFFERING || ps.state == PlaybackState.STATE_CONNECTING ||
            ps.state == PlaybackState.STATE_SKIPPING_TO_NEXT || ps.state == PlaybackState.STATE_SKIPPING_TO_PREVIOUS ||
            ps.state == PlaybackState.STATE_SKIPPING_TO_QUEUE_ITEM
        if (!playingNow && !buffering) { releaseEffect(); return }
        if (current.playbackInfo?.playbackType == MediaController.PlaybackInfo.PLAYBACK_TYPE_REMOTE) {
            releaseEffect(); return
        }
        val uid = uidForPackage(current.packageName)
        if (uid < 0) {
            if (now - lastDiagnosticAt >= 5000) {
                lastDiagnosticAt = now
                Log.w(TAG, "source UID unresolved for ${current.packageName}; Bridge bypassed")
            }
            releaseEffect()
            return
        }
        val resolved = sessionFor(uid)
        // Preserve the attached chain across a brief no-audio gap.
        val session = if (resolved > 0) resolved else attachedSession
        if (resolved <= 0 || buffering) {
            if (noAudioSince == 0L) noAudioSince = now
            // The carrier can cover a bounded natural gap, never an indefinite stop.
            if (now - noAudioSince > 2500) { releaseEffect(); return }
        } else noAudioSince = 0
        if (session > 0 && !attach(session)) return
        if (fx == null) return
        val fade = setting(KEY_FADE_MS, 10000).coerceIn(250, 12000)
        val style = setting(KEY_STYLE, 3).coerceIn(0, 3)
        if (fade != appliedFade && send(1, fade)) appliedFade = fade
        if (style != appliedStyle && send(9, style)) appliedStyle = style
        val duration = current.metadata?.getLong(MediaMetadata.METADATA_KEY_DURATION) ?: 0
        val pos = BridgeTiming.position(ps.position, ps.lastPositionUpdateTime, now,
            ps.playbackSpeed, playingNow, duration)
        val key = key(current)
        val album = current.metadata?.getString(MediaMetadata.METADATA_KEY_ALBUM)
        val albumArtist = current.metadata?.getString(MediaMetadata.METADATA_KEY_ALBUM_ARTIST)
            ?: current.metadata?.getString(MediaMetadata.METADATA_KEY_ARTIST)
        val trackNumber = current.metadata?.getLong(MediaMetadata.METADATA_KEY_TRACK_NUMBER) ?: 0
        val changed = key != null && lastKey != null && key != lastKey
        if (changed && !BridgeTiming.recoverableBoundary(pos)) {
            if (pendingMetadataKey != key) {
                pendingMetadataKey = key; pendingMetadataAt = now
            }
            if (now - pendingMetadataAt < 1000) return
            // No trustworthy origin arrived within the bounded recovery window.
            // Adopt the new identity without mixing an arbitrary old fragment.
            send(8); armedKey = null; boundaryAt = now; boundaryWasReset = false
            lastKey = key; lastPosition = pos; lastPositionAt = now
            lastAlbum = album; lastAlbumArtist = albumArtist; lastTrackNumber = trackNumber
            lastSpeed = if (playingNow) ps.playbackSpeed else 0f
            pendingMetadataKey = null
            Log.i(TAG, "boundary unrecoverable age=$pos; transition bypassed")
            return
        }
        pendingMetadataKey = null
        val seek = !changed && lastPositionAt > 0 && playingNow &&
            BridgeTiming.isSeek(lastPosition, lastPositionAt, lastSpeed, pos, now)
        val repeat = seek && duration > 0 && lastPosition > duration - 2500 && pos < 1000
        val duplicate = BridgeTiming.duplicateBoundary(boundaryAt, boundaryPosition, now, pos,
            changed, boundaryWasReset)
        val preserveAlbum = changed && setting(KEY_PRESERVE_ALBUM, 1) != 0 &&
            BridgeTiming.consecutiveAlbum(lastAlbum, lastAlbumArtist, lastTrackNumber,
                album, albumArtist, trackNumber)
        if (preserveAlbum) {
            send(8); armedKey = null; boundaryAt = now; boundaryPosition = pos
            boundaryWasReset = false
            Log.i(TAG, "consecutive album playback preserved")
        } else if ((changed || repeat) && !duplicate) {
            // Natural and manual track advances both get a short tail bridge.
            // Seeking within the same track remains an immediate cancellation.
            val predicted = armedKey != null && armedKey == lastKey &&
                now >= expectedBoundaryAt && now - expectedBoundaryAt <= 1500
            pushProfile(key)
            // Confirmation is always sent, including after a predicted deadline.
            // IDs make a retry harmless and allow a distinct rapid skip to replace
            // an active transition without replaying the older outgoing tail.
            val id = transitionId + 1
            if (!send(12, pos.coerceIn(0, 1000).toInt(), id)) return
            transitionId = id
            announceTransition(fade)
            boundaryAt = now
            boundaryPosition = pos
            boundaryWasReset = repeat
            armedKey = null
            Log.i(TAG, "boundary id=$id session=$session introAge=$pos predicted=$predicted")
        } else if ((changed || repeat) && duplicate) {
            if (changed) { boundaryWasReset = false; pushProfile(key) }
        } else if (seek && !changed && !repeat) {
            send(8); armedKey = null; boundaryAt = now
            Log.i(TAG, "seek -> cancel and clear history")
        }
        if (playingNow && key != null && key != armedKey && duration > 0 &&
            ps.playbackSpeed in 0.95f..1.05f && duration - pos in 1..1000 && now - boundaryAt > 2500) {
            val remaining = ((duration - pos) / ps.playbackSpeed).toInt()
            if (send(2, remaining)) { armedKey = key; expectedBoundaryAt = now + remaining; Log.i(TAG, "arm session=$session remaining=$remaining") }
        }
        lastKey = key; lastPosition = pos; lastPositionAt = now
        lastAlbum = album; lastAlbumArtist = albumArtist; lastTrackNumber = trackNumber
        lastSpeed = if (playingNow) ps.playbackSpeed else 0f
        if (key != null && now - lastProfileAt >= 2000 && now - boundaryAt >= 5000) {
            lastProfileAt = now
            get(11, 14)?.let { a ->
                if (a[0] > 0 && a[4] >= 550) {
                    val section = if (pos <= 15000) "intro"
                        else if (duration > 0 && duration - pos <= 15000) "outro" else null
                    if (section == null) return@let
                    val profileKey = "$key:$section"
                    val p = intArrayOf(a[0], a[1], a[4], a[5], a[6], a[7], a[8], a[13])
                    val edit = profiles.edit()
                    if (profiles.all.size >= 500 && !profiles.contains(profileKey))
                        profiles.all.keys.firstOrNull()?.let { edit.remove(it) }
                    edit.putString(profileKey, "${System.currentTimeMillis()},${p.joinToString(",")}").apply()
                }
            }
        }
        if (now - lastDiagnosticAt >= 5000) {
            lastDiagnosticAt = now
            Log.i(TAG, "v3 uid=$uid session=$attachedSession pos=$pos remaining=${duration-pos} " +
                "diagnostics=${get(13, 12)?.joinToString(",")} " +
                "render=${get(17, 4)?.joinToString(",")}")
        }
    }
}
