package gg.multiplex.core.offline

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.TimelineState
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.map
import gg.multiplex.core.playback.ProgressAction
import gg.multiplex.core.playback.ProgressTracker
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
    val scrobbled: Boolean,
) {
    /** Where to start playing: [positionMs], or the beginning again once it is far enough in to count as watched. */
    val startMs: Long get() = if (durationMs != null && durationMs > 0 && positionMs >= durationMs * ProgressTracker.SCROBBLE_FRACTION) 0 else positionMs
}

/**
 * Offline watch progress waiting for connectivity: the newest position per item, and a scrobble
 * that is never dropped once earned. Persisted as JSON so it survives a cold start in airplane mode.
 */
@Serializable
data class ProgressQueue(
    val entries: List<PendingProgress> = emptyList(),
    /** Last known local positions survive successful delivery, even on a later offline launch. */
    val resumes: List<PendingProgress> = emptyList(),
) {
    fun resume(key: DownloadKey): PendingProgress? = of(key) ?: resumes.firstOrNull { it.key == key }

    fun of(key: DownloadKey): PendingProgress? = entries.firstOrNull { it.key == key }

    /** Folds a report that could not be delivered into the queue. */
    fun record(key: DownloadKey, action: ProgressAction, downloaded: Boolean = false): ProgressQueue {
        val current = resume(key)
        val next = when (action) {
            is ProgressAction.Timeline -> PendingProgress(key, maxOf(0, action.timeMs), action.durationMs ?: current?.durationMs, of(key)?.scrobbled == true)
            is ProgressAction.Scrobble -> current?.copy(scrobbled = true) ?: PendingProgress(key, 0, null, scrobbled = true)
        }
        val queue = replace(key, next)
        if (!downloaded) return queue
        return queue.copy(resumes = resumes.filterNot { it.key == key } + next)
    }

    /**
     * Folds a report the server accepted. A delivered scrobble settles the item; a delivered
     * timeline settles the position but keeps an undelivered scrobble queued.
     */
    fun acknowledge(key: DownloadKey, action: ProgressAction): ProgressQueue {
        val current = of(key) ?: return this
        return when (action) {
            is ProgressAction.Scrobble -> replace(key, null)
            is ProgressAction.Timeline -> replace(key, if (current.scrobbled) current.copy(positionMs = maxOf(0, action.timeMs)) else null)
        }
    }

    /**
     * Forgets the saved position of [key] after an explicit Mark Watched or Mark Unwatched, so a late
     * sync cannot undo it. A [downloaded] copy keeps a zero resume point: its stored metadata may
     * still carry the old offset.
     */
    fun reset(key: DownloadKey, downloaded: Boolean): ProgressQueue = ProgressQueue(
        entries = entries.filterNot { it.key == key },
        resumes = resumes.filterNot { it.key == key } + listOfNotNull(PendingProgress(key, 0, null, scrobbled = false).takeIf { downloaded }),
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
     * Sends every pending entry of [profileUuid] whose server is in [servers] as a `stopped`
     * `/:/timeline` at the saved position, then `/:/scrobble` when the item was finished.
     * Entries for other profiles or unreachable servers stay queued untouched. An entry saved before
     * the player knew the duration takes it from the server, since PMS refuses a report without one.
     */
    suspend fun flush(library: LibraryClient, queue: ProgressQueue, profileUuid: String, servers: List<VerifiedServer>): SyncResult {
        val synced = mutableListOf<PendingProgress>()
        val failures = mutableListOf<PlexError>()
        queue.entries.filter { it.key.profileUuid == profileUuid }.forEach { entry ->
            val server = servers.firstOrNull { it.machineIdentifier == entry.key.serverMachineId } ?: return@forEach
            val duration = entry.durationMs?.takeIf { it > 0 }?.let { PlexResult.ok(it) }
                ?: library.metadata(server, entry.key.ratingKey).map { it.duration }
            val timeline = duration.flatMap { library.timeline(server, entry.key.ratingKey, TimelineState.Stopped, entry.positionMs, it) }
            val outcome = if (timeline is PlexResult.Ok && entry.scrobbled) library.scrobble(server, entry.key.ratingKey) else timeline
            when (outcome) {
                is PlexResult.Ok -> synced += entry
                is PlexResult.Err -> failures += outcome.error
            }
        }
        return SyncResult(synced, failures)
    }
}
