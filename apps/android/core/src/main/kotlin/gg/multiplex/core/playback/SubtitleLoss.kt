package gg.multiplex.core.playback

import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.StreamKind
import gg.multiplex.core.media.StreamSelection

/** What a subtitle costs that the server has to draw into the picture. */
object SubtitleLoss {
    /**
     * In the words every Multiplex app uses. The server encodes the video for it, without HDR and with
     * sound in two channels. Null when nothing is lost that this device would have had. [hdrScreen] says
     * whether it can show HDR at all.
     */
    fun of(intent: PlaybackIntent, item: MediaItem, hdrScreen: Boolean): String? {
        val part = item.firstPart
        if (intent !is PlaybackIntent.Hls || !intent.encodedForSubtitle || part == null) return null
        val audioId = StreamSelection.of(part).audioStreamId
        val channels = part.streams(StreamKind.Audio).firstOrNull { it.id == audioId }?.channels ?: 0
        val lost = listOfNotNull(
            "HDR".takeIf { hdrScreen && part.streams(StreamKind.Video).firstOrNull()?.isHdr == true },
            "surround sound".takeIf { channels > 2 },
        )
        return if (lost.isEmpty()) null else "Your server draws these into the picture, so you lose ${lost.joinToString(" and ")}."
    }
}
