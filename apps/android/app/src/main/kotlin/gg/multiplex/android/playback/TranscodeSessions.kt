package gg.multiplex.android.playback

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.playback.PlaybackIntent
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.launch

/** Main-thread ownership follows the service player, including background queue transitions. */
class TranscodeSessions(private val library: LibraryClient, private val scope: CoroutineScope) {
    private var server: VerifiedServer? = null
    private var sessions = emptySet<String>()
    private var active: String? = null
    val errors = MutableSharedFlow<String>()

    fun replace(server: VerifiedServer?, queue: List<QueueEntry>, start: Int) {
        stop()
        this.server = server
        sessions = queue.mapNotNull { (it.intent as? PlaybackIntent.Hls)?.transcodeSession }.toSet()
        active = (queue[start].intent as? PlaybackIntent.Hls)?.transcodeSession
    }

    /** A queue entry added after [replace], played from the same server. */
    fun add(entry: QueueEntry) {
        (entry.intent as? PlaybackIntent.Hls)?.transcodeSession?.let { sessions = sessions + it }
    }

    fun transition(mediaId: String?) {
        if (mediaId == active) return
        stop()
        active = mediaId?.takeIf { it in sessions }
    }

    fun stop() {
        val id = active ?: return
        active = null
        val owner = server ?: return
        scope.launch {
            val result = library.stopTranscode(owner, id)
            if (result is PlexResult.Err && (result.error as? PlexError.Http)?.status != 404) {
                errors.emit(result.error.message)
            }
        }
    }
}
