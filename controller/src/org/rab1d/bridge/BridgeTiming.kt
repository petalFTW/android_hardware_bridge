/* SPDX-License-Identifier: Apache-2.0 */
package org.rab1d.bridge

// Kept Android-free for deterministic controller timing tests.
internal object BridgeTiming {
    fun identity(id: String?, title: String?, artist: String?): String? =
        if (!id.isNullOrBlank()) "id:$id"
        else if (!title.isNullOrBlank()) "title:$title\u0000${artist.orEmpty()}"
        else null

    // Position reset and metadata replacement can describe the same boundary
    // in separate callbacks. Compare their inferred playback origins.
    fun sameBoundary(previousAt: Long, previousPosition: Long, now: Long, position: Long): Boolean =
        previousAt > 0 && now - previousAt in 0..1000 &&
            kotlin.math.abs((now - position) - (previousAt - previousPosition)) <= 250

    // A position reset followed by new metadata is one event. Two different
    // metadata replacements can be two rapid skips, even inside the debounce.
    fun duplicateBoundary(previousAt: Long, previousPosition: Long, now: Long, position: Long,
                          metadataChanged: Boolean, previousWasReset: Boolean): Boolean =
        sameBoundary(previousAt, previousPosition, now, position) &&
            (!metadataChanged || previousWasReset)

    // The DSP retains at most one second of incoming age for boundary recovery.
    // Early metadata with the old position must wait; very late metadata must
    // settle without replaying a falsely identified outgoing tail.
    fun recoverableBoundary(position: Long): Boolean = position in 0..1000

    fun consecutiveAlbum(albumA: String?, artistA: String?, numberA: Long,
                         albumB: String?, artistB: String?, numberB: Long): Boolean =
        !albumA.isNullOrBlank() && !artistA.isNullOrBlank() && albumA == albumB &&
            artistA == artistB && numberA > 0 && numberB == numberA + 1

    fun position(raw: Long, updated: Long, now: Long, speed: Float,
                 advancing: Boolean, duration: Long): Long {
        val age = if (updated > 0 && updated <= now) now - updated else 0L
        val delta = if (advancing && speed.isFinite() && speed > 0) age * speed.toDouble() else 0.0
        val p = (raw.coerceAtLeast(0).toDouble() + delta).coerceAtMost(Long.MAX_VALUE.toDouble()).toLong()
        return if (duration > 0) p.coerceIn(0, duration) else p.coerceAtLeast(0)
    }
    fun isSeek(previous: Long, previousAt: Long, speed: Float, position: Long, now: Long): Boolean {
        if (previousAt <= 0 || now < previousAt) return false
        val expected = previous + ((now - previousAt) * speed.toDouble()).toLong()
        return kotlin.math.abs(position - expected) > 2000
    }
}
