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
         * The conversion to ask for after [fault] stopped [intent], or null to show the error. A file
         * played as it is gets one attempt: [tried] is what it already used. A converted stream has
         * nothing left to convert but a video the server only copied.
         */
        fun after(fault: PlaybackFault, intent: PlaybackIntent, tried: Conversion?): Conversion? = when (intent) {
            is PlaybackIntent.Direct if tried == null -> when (fault) {
                PlaybackFault.VideoDecoder -> Video
                PlaybackFault.AudioDecoder -> Audio
                PlaybackFault.File -> Container
                PlaybackFault.Connection, PlaybackFault.Other -> null
            }
            is PlaybackIntent.Hls if intent.copiesVideo && fault == PlaybackFault.VideoDecoder -> Video
            else -> null
        }
    }
}
