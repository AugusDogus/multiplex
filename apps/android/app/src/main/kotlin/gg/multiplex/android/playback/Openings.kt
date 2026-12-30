package gg.multiplex.android.playback

import android.net.Uri
import androidx.annotation.OptIn
import androidx.core.net.toUri
import androidx.media3.common.C
import androidx.media3.common.MediaItem
import androidx.media3.common.PlaybackException
import androidx.media3.common.Player
import androidx.media3.common.Timeline
import androidx.media3.common.util.UnstableApi
import gg.multiplex.core.playback.PlaybackPlanner

/**
 * Has the server prepare each stream from where it will play. Asked for one from its beginning, it has to
 * start over for the place, which takes seconds. Every stream passes here just before it opens: with a
 * place to go on from, after a change of quality or tracks, after an error, and ahead of its turn in the
 * queue. Noted on the player's thread, read on those that load.
 */
@OptIn(UnstableApi::class)
class Openings(private val places: QueuedPlaces) {
    @Volatile private var fromMs = emptyMap<String, Long>()

    /** To be called before any other listener is added: one may have the player open a stream again. */
    fun follow(player: Player) = player.addListener(object : Player.Listener {
        // Not `onEvents`, which comes too late: the player can have begun to load by then.
        override fun onTimelineChanged(timeline: Timeline, reason: Int) = note(player)
        override fun onMediaItemTransition(mediaItem: MediaItem?, reason: Int) = note(player)
        override fun onPositionDiscontinuity(oldPosition: Player.PositionInfo, newPosition: Player.PositionInfo, reason: Int) = note(player)
        override fun onPlayerError(error: PlaybackException) = note(player)
    })

    /** A new queue that starts at [startMs] in [items]`[start]`. To be called before the player gets it. */
    fun expect(items: List<MediaItem>, start: Int, startMs: Long) {
        fromMs = items.withIndex().associate { (index, item) ->
            item.localConfiguration?.uri.toString() to if (index == start) startMs else item.placeMs
        }
    }

    private fun note(player: Player) {
        fromMs = (0 until player.mediaItemCount).associate { index ->
            val item = player.getMediaItemAt(index)
            val placeMs = if (index == player.currentMediaItemIndex) player.placeMs() else places.ahead(item.mediaId, item.placeMs)
            item.localConfiguration?.uri.toString() to placeMs
        }
    }

    /** The address to open instead of [stream]. */
    fun of(stream: Uri): Uri {
        val address = stream.toString()
        return fromMs[address]?.let { PlaybackPlanner.preparedFrom(address, it).toUri() } ?: stream
    }

    /** The server has nothing to prepare at the very end. */
    private fun Player.placeMs(): Long =
        if (duration == C.TIME_UNSET) currentPosition else minOf(currentPosition, maxOf(0, duration - END_SLACK_MS))
}
