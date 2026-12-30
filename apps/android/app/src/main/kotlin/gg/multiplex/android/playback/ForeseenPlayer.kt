package gg.multiplex.android.playback

import androidx.annotation.OptIn
import androidx.media3.common.C
import androidx.media3.common.ForwardingPlayer
import androidx.media3.common.MediaItem
import androidx.media3.common.Player
import androidx.media3.common.util.UnstableApi
import gg.multiplex.core.playback.PlaybackPlanner

/**
 * [player] for those who control it. A player that is already at work begins to load what it is given
 * before its listeners hear of it, so [openings] is told first.
 *
 * A video that the server converts is opened anew when it goes to a place that is not loaded. The server
 * makes the pieces of a stream in order: asked for one elsewhere it takes seconds to go there, and one
 * that it made before a jump back it never sends again. Opened at that place, it goes on there at once.
 * Tracks, speed and whether it is paused stay as they are.
 */
@OptIn(UnstableApi::class)
class ForeseenPlayer(private val player: Player, private val openings: Openings) : ForwardingPlayer(player) {
    override fun setMediaItems(mediaItems: List<MediaItem>, startIndex: Int, startPositionMs: Long) {
        openings.expect(mediaItems, startIndex, startPositionMs)
        player.setMediaItems(mediaItems, startIndex, startPositionMs)
    }

    /** Opens what plays anew at its place, whatever the player waits for. */
    fun reopen() {
        val items = (0 until player.mediaItemCount).map(player::getMediaItemAt)
        if (items.isEmpty()) return
        setMediaItems(items, player.currentMediaItemIndex, player.currentPosition)
        // Without effect on a player that is at work already.
        player.prepare()
    }

    override fun seekTo(positionMs: Long) = seekTo(player.currentMediaItemIndex, positionMs)

    override fun seekTo(mediaItemIndex: Int, positionMs: Long) {
        // A video plays alone, so no queue is loaded again with it.
        val video = player.currentMediaItem?.takeIf { player.mediaItemCount == 1 && PlaybackPlanner.tellsFilmTime(it.localConfiguration?.uri.toString()) }
        if (video != null && isFar(positionMs)) setMediaItems(listOf(video), 0, positionMs) else player.seekTo(mediaItemIndex, positionMs)
    }

    // The keys of a remote or a headset.
    override fun seekBack() = step(-seekBackIncrement)

    override fun seekForward() = step(seekForwardIncrement)

    private fun step(byMs: Long) {
        val toMs = maxOf(0, player.currentPosition + byMs)
        seekTo(if (player.duration == C.TIME_UNSET) toMs else minOf(toMs, player.duration))
    }

    private fun isFar(positionMs: Long): Boolean = when {
        player.playbackState == Player.STATE_IDLE -> false
        // The server has nothing to prepare at the very end.
        player.duration != C.TIME_UNSET && positionMs > player.duration - END_SLACK_MS -> false
        else -> positionMs !in player.currentPosition..player.bufferedPosition + NEXT_PIECE_MS
    }

    private companion object {
        /** The server is at the next piece already. */
        const val NEXT_PIECE_MS = 10_000L
    }
}
