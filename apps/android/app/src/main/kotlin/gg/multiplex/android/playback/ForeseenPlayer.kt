package gg.multiplex.android.playback

import androidx.annotation.OptIn
import androidx.media3.common.ForwardingPlayer
import androidx.media3.common.MediaItem
import androidx.media3.common.Player
import androidx.media3.common.util.UnstableApi

/**
 * [player] for those who control it. A player that is already at work begins to load what it is given
 * before its listeners hear of it, so [openings] is told first.
 */
@OptIn(UnstableApi::class)
class ForeseenPlayer(private val player: Player, private val openings: Openings) : ForwardingPlayer(player) {
    override fun setMediaItems(mediaItems: List<MediaItem>, startIndex: Int, startPositionMs: Long) {
        openings.expect(mediaItems, startIndex, startPositionMs)
        player.setMediaItems(mediaItems, startIndex, startPositionMs)
    }
}
