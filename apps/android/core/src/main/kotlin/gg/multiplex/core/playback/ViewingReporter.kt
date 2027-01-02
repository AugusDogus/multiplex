package gg.multiplex.core.playback

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.TimelineState
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.offline.DownloadKey

/**
 * Delivers playback reports, one at a time, so that PMS counts each viewing once. PMS counts a view for
 * a report from the end when the one it heard before was from somewhere past the start. Reports can
 * get lost on the way, so this keeps to what the server accepted.
 */
class ViewingReporter(private val library: LibraryClient) {
    private sealed interface Heard {
        data object Nothing : Heard
        data class Underway(val key: DownloadKey) : Heard
        data class Counted(val key: DownloadKey) : Heard
    }

    private var heard: Heard = Heard.Nothing

    /** Whether the server owes [key] a view for [report], were it to get lost. */
    fun owes(key: DownloadKey, report: ProgressReport): Boolean = report.watched && heard != Heard.Counted(key)

    suspend fun send(server: VerifiedServer, key: DownloadKey, report: ProgressReport): PlexResult<Unit> {
        // It can have waited until after a change of profile.
        val library = library.of(key.profileUuid)
        val place = report.placeMs
        if (report.watched && heard != Heard.Underway(key) && heard != Heard.Counted(key) && place != null) {
            val before = library.timeline(server, key.ratingKey, TimelineState.Playing, place, report.durationMs)
            if (before is PlexResult.Err) return before
        }
        val sent = library.timeline(server, key.ratingKey, report.state, report.timeMs, report.durationMs)
        if (sent is PlexResult.Ok) {
            heard = when {
                report.watched -> Heard.Counted(key)
                report.timeMs > 0 -> Heard.Underway(key)
                else -> Heard.Nothing
            }
        }
        return sent
    }
}
