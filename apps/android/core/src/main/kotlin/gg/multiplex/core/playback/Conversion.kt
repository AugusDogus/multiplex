package gg.multiplex.core.playback

/** What stopped the player, as far as it decides whether another stream would play. */
enum class PlaybackFault { VideoDecoder, AudioDecoder, File, Connection, Other }

/**
 * What the server has to convert because the player failed on the original, whatever the device
 * says it can play. Each one also rules out direct play.
 */
enum class Conversion {
    /** Only the file around the streams: the video is copied. */
    Container,
    Audio,
    Video,
    ;

    companion object {
        /**
         * The conversion to ask for after [fault] stopped [intent], or null to show the error. Only
         * a file played as it is has anything left to convert, and each item gets one attempt:
         * [tried] is what it already used.
         */
        fun after(fault: PlaybackFault, intent: PlaybackIntent, tried: Conversion?): Conversion? {
            if (intent !is PlaybackIntent.Direct || tried != null) return null
            return when (fault) {
                PlaybackFault.VideoDecoder -> Video
                PlaybackFault.AudioDecoder -> Audio
                PlaybackFault.File -> Container
                PlaybackFault.Connection, PlaybackFault.Other -> null
            }
        }
    }
}
