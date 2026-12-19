package gg.multiplex.android.playback

import android.media.MediaCodecList
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.playback.AudioMime
import gg.multiplex.core.playback.DecoderSupport
import gg.multiplex.core.playback.MediaTrack

/** Answers direct-play questions from the device's `MediaCodecList` and ExoPlayer's extractors. */
class AndroidDecoderSupport : DecoderSupport {
    private val decoders by lazy { MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos.filterNot { it.isEncoder } }
    private val decoderTypes by lazy { decoders.flatMap { info -> info.supportedTypes.map { it.lowercase() } }.toSet() }

    override fun supportsAudio(codec: String): Boolean {
        val mime = AudioMime.of(codec) ?: return false
        return mime in decoderTypes
    }

    override fun canDirectPlay(track: MediaTrack, container: String, media: MediaInfo): Boolean {
        val containers = if (track == MediaTrack.Audio) AUDIO_CONTAINERS else VIDEO_CONTAINERS
        if (container !in containers) return false
        if (media.audioCodec?.let(::supportsAudio) == false) return false
        if (track == MediaTrack.Audio) return true
        val videoMime = media.videoCodec?.let { VIDEO_MIME[it.lowercase()] } ?: return false
        val width = media.width ?: 0
        val height = media.height ?: 0
        return decoders.any { info ->
            info.supportedTypes.any { it.equals(videoMime, ignoreCase = true) } &&
                (width == 0 || height == 0 || info.getCapabilitiesForType(videoMime).videoCapabilities?.isSizeSupported(width, height) == true)
        }
    }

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
    }
}
