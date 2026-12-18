package gg.multiplex.android.playback

import android.media.MediaCodecList
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.playback.DecoderSupport
import gg.multiplex.core.playback.MediaTrack

/** Answers direct-play questions from the device's `MediaCodecList` and ExoPlayer's extractors. */
class AndroidDecoderSupport(private val codecs: MediaCodecList = MediaCodecList(MediaCodecList.REGULAR_CODECS)) : DecoderSupport {
    override fun canDirectPlay(track: MediaTrack, container: String, media: MediaInfo): Boolean {
        val containers = if (track == MediaTrack.Audio) AUDIO_CONTAINERS else VIDEO_CONTAINERS
        if (container !in containers) return false
        val audioOk = media.audioCodec?.let { codec -> AUDIO_MIME[codec]?.let(::hasDecoder) ?: false } ?: true
        if (track == MediaTrack.Audio) return audioOk
        val videoMime = media.videoCodec?.let { VIDEO_MIME[it] } ?: return false
        val width = media.width ?: 0
        val height = media.height ?: 0
        val videoOk = codecs.codecInfos.any { info ->
            !info.isEncoder && info.supportedTypes.any { it.equals(videoMime, ignoreCase = true) } &&
                (width == 0 || height == 0 || info.getCapabilitiesForType(videoMime).videoCapabilities?.isSizeSupported(width, height) == true)
        }
        return videoOk && audioOk
    }

    private fun hasDecoder(mime: String): Boolean =
        codecs.codecInfos.any { info -> !info.isEncoder && info.supportedTypes.any { it.equals(mime, ignoreCase = true) } }

    private companion object {
        val VIDEO_CONTAINERS = setOf("mp4", "mov", "m4v", "mkv", "webm", "ts", "mpegts")
        val AUDIO_CONTAINERS = setOf("mp3", "flac", "m4a", "mp4", "aac", "ogg", "opus", "wav")
        val VIDEO_MIME = mapOf(
            "h264" to "video/avc",
            "hevc" to "video/hevc",
            "av1" to "video/av01",
            "vp9" to "video/x-vnd.on2.vp9",
            "mpeg2video" to "video/mpeg2",
        )
        val AUDIO_MIME = mapOf(
            "aac" to "audio/mp4a-latm",
            "mp3" to "audio/mpeg",
            "flac" to "audio/flac",
            "opus" to "audio/opus",
            "vorbis" to "audio/vorbis",
            "ac3" to "audio/ac3",
            "eac3" to "audio/eac3",
            "pcm" to "audio/raw",
        )
    }
}
