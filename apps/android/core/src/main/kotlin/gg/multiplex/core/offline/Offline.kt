package gg.multiplex.core.offline

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.TimelineState
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.ProgressReport
import gg.multiplex.core.playback.WatchRule
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

/**
 * Who an offline copy belongs to: one Plex Home profile on one server. Restricted profiles never
 * see another profile's copies, and equal rating keys on two servers never meet.
 */
@Serializable
data class OfflineScope(val profileUuid: String, val serverMachineId: String) {
    fun key(ratingKey: String): DownloadKey = DownloadKey(profileUuid, serverMachineId, ratingKey)
}

/** Identity of one offline copy and of its pending watch progress. */
@Serializable
data class DownloadKey(val profileUuid: String, val serverMachineId: String, val ratingKey: String) {
    val scope: OfflineScope get() = OfflineScope(profileUuid, serverMachineId)
}

/** Metadata stored next to a completed offline file, enough to browse and play it with no network. */
@Serializable
data class DownloadRecord(val key: DownloadKey, val serverName: String, val item: MediaItem)

/** Watch progress for [key] that has not reached its server yet. */
@Serializable
data class PendingProgress(
    val key: DownloadKey,
    val positionMs: Long,
    val durationMs: Long?,
    /** Whether a viewing got far enough to count since the server last heard. */
    @SerialName("scrobbled") val finished: Boolean,
    /** Whether [positionMs] itself is that far in; null in entries saved before this was kept, which were all judged as videos. */
    val atEnd: Boolean? = null,
    /** When this was, in Unix milliseconds; null in entries saved before this was kept. */
    val savedAtMs: Long? = null,
) {
    /** Whether the server knows of a later viewing than this one, such as on another device. */
    fun isOutdatedBy(item: MediaItem): Boolean = savedAtMs != null && (item.lastViewedAt ?: 0) * 1_000 > savedAtMs

    val isAtEnd: Boolean get() = atEnd ?: WatchRule.isWatched(MediaTrack.Video, positionMs, durationMs)

    /** Where to start playing: [positionMs], or the beginning again once it is far enough in to count as watched. */
    val startMs: Long get() = if (isAtEnd) 0 else positionMs
}

/**
 * Offline watch progress waiting for connectivity: the newest position per item, and a finished
 * viewing that is never dropped. Persisted as JSON so it survives a cold start in airplane mode.
 */
@Serializable
data class ProgressQueue(
    val entries: List<PendingProgress> = emptyList(),
    /** Last known local positions survive successful delivery, even on a later offline launch. */
    val resumes: List<PendingProgress> = emptyList(),
) {
    fun resume(key: DownloadKey): PendingProgress? = of(key) ?: resumes.firstOrNull { it.key == key }

    fun of(key: DownloadKey): PendingProgress? = entries.firstOrNull { it.key == key }

    /**
     * Folds a report that could not be delivered into the queue. One from the end leaves nothing to
     * deliver unless the server still owes the viewing its view.
     */
    fun record(key: DownloadKey, report: ProgressReport, downloaded: Boolean = false, owed: Boolean = report.watched, nowMs: Long? = null): ProgressQueue {
        val next = PendingProgress(key, report.timeMs, report.durationMs, finished = report.watched || of(key)?.finished == true, atEnd = report.watched, savedAtMs = nowMs)
        val queue = if (report.watched && !owed) this else replace(key, next)
        if (!downloaded) return queue
        return queue.copy(resumes = resumes.filterNot { it.key == key } + next)
    }

    /**
     * Folds a report the server accepted. It settles the position, and the viewing too when the server
     * counts one for it; otherwise a finished viewing stays queued.
     */
    fun acknowledge(key: DownloadKey, report: ProgressReport): ProgressQueue {
        val current = of(key) ?: return this
        return replace(key, if (current.finished && !report.watched) current.copy(positionMs = report.timeMs, atEnd = false) else null)
    }

    /**
     * Forgets the saved position of [key] after an explicit Mark Watched or Mark Unwatched, so a late
     * sync cannot undo it. A [downloaded] copy keeps a zero resume point: its stored metadata may
     * still carry the old offset.
     */
    fun reset(key: DownloadKey, downloaded: Boolean): ProgressQueue = ProgressQueue(
        entries = entries.filterNot { it.key == key },
        resumes = resumes.filterNot { it.key == key } + listOfNotNull(PendingProgress(key, 0, null, finished = false).takeIf { downloaded }),
    )

    /** Drops entries that were synced, unless they changed while the sync was in flight. */
    fun without(synced: List<PendingProgress>): ProgressQueue = copy(entries = entries.filterNot { it in synced })

    private fun replace(key: DownloadKey, entry: PendingProgress?): ProgressQueue =
        copy(entries = entries.filterNot { it.key == key } + listOfNotNull(entry))

    companion object {
        val Empty = ProgressQueue()
    }
}

/** Outcome of one sync pass: what reached its server, and why the rest did not. */
data class SyncResult(val synced: List<PendingProgress>, val failures: List<PlexError>)

object OfflineSync {
    /**
     * Sends every pending entry of [profileUuid] whose server is in [servers]. A finished viewing goes
     * as one `/:/scrobble`, which is one view; a report from the end as well would count another. A
     * place that is not at the end goes as a `stopped` `/:/timeline`, after the scrobble, which drops it.
     * Entries for other profiles or unreachable servers stay queued untouched, and so does a finished
     * viewing of [playing], whose own reports are still to come. An entry saved before the player knew
     * the duration takes it from the server, since PMS refuses a report without one. A later viewing
     * that the server knows of keeps its place.
     */
    suspend fun flush(library: LibraryClient, queue: ProgressQueue, profileUuid: String, servers: List<VerifiedServer>, playing: DownloadKey? = null): SyncResult {
        val synced = mutableListOf<PendingProgress>()
        val failures = mutableListOf<PlexError>()
        queue.entries.filter { it.key.profileUuid == profileUuid && !(it.finished && it.key == playing) }.forEach { entry ->
            val server = servers.firstOrNull { it.machineIdentifier == entry.key.serverMachineId } ?: return@forEach
            val known = if (entry.savedAtMs == null && entry.durationMs != null) null else when (val found = library.metadata(server, entry.key.ratingKey)) {
                is PlexResult.Err -> {
                    failures += found.error
                    return@forEach
                }
                is PlexResult.Ok -> found.value
            }
            val later = known?.takeIf(entry::isOutdatedBy)
            val counted = if (entry.finished) library.scrobble(server, entry.key.ratingKey) else null
            if (counted is PlexResult.Err) {
                failures += counted.error
                return@forEach
            }
            val placed = when {
                // Counting a view drops the place, also that of a later viewing.
                later != null -> later.viewOffset?.takeIf { entry.finished && it > 0 }?.let { place(library, server, entry, it, later.duration) } ?: PlexResult.ok(Unit)
                entry.finished && entry.isAtEnd -> null
                else -> place(library, server, entry, entry.positionMs, entry.durationMs?.takeIf { it > 0 } ?: known?.duration)
            }
            if (placed is PlexResult.Err) failures += placed.error
            // Sending a counted viewing again would count it twice, so its place is not worth a retry.
            if (counted != null || placed is PlexResult.Ok) synced += entry
        }
        return SyncResult(synced, failures)
    }

    private suspend fun place(library: LibraryClient, server: VerifiedServer, entry: PendingProgress, positionMs: Long, durationMs: Long?): PlexResult<Unit> =
        library.timeline(server, entry.key.ratingKey, TimelineState.Stopped, positionMs, durationMs)
}
