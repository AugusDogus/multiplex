package gg.multiplex.core.playback

import gg.multiplex.core.media.Marker
import gg.multiplex.core.media.MarkerKind
import gg.multiplex.core.media.MediaItem

/** The single floating prompt the player shows at a playhead position. */
sealed interface PlayerPrompt {
    data object None : PlayerPrompt
    data class SkipIntro(val marker: Marker) : PlayerPrompt
    data class SkipCredits(val marker: Marker) : PlayerPrompt
    data class UpNext(val next: MediaItem) : PlayerPrompt

    companion object {
        /** Up Next appears this close to the end when the item has no credits marker. */
        const val UP_NEXT_LEAD_MS = 30_000L

        /**
         * Intro markers offer Skip Intro. Credits (or the last [UP_NEXT_LEAD_MS] without a credits
         * marker) offer Up Next when there is a next item, otherwise Skip Credits.
         */
        fun at(item: MediaItem, positionMs: Long, durationMs: Long?, next: MediaItem?): PlayerPrompt {
            val marker = item.activeMarker(positionMs)
            if (marker?.kind == MarkerKind.Intro) return SkipIntro(marker)
            val hasCredits = item.markers.any { it.kind == MarkerKind.Credits }
            val nearEnd = durationMs != null && durationMs > UP_NEXT_LEAD_MS && !hasCredits && positionMs >= durationMs - UP_NEXT_LEAD_MS
            val inCredits = marker?.kind == MarkerKind.Credits
            return when {
                (inCredits || nearEnd) && next != null -> UpNext(next)
                marker != null && marker.kind == MarkerKind.Credits -> SkipCredits(marker)
                else -> None
            }
        }
    }
}
