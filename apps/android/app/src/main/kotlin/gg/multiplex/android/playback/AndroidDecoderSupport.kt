package gg.multiplex.android.playback

import android.media.MediaCodecInfo.CodecCapabilities
import android.media.MediaCodecInfo.CodecProfileLevel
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
        return supportsVideo(media)
    }

    override fun supportsVideo(media: MediaInfo): Boolean {
        val videoMime = media.videoCodec?.let { VIDEO_MIME[it.lowercase()] } ?: return false
        val width = media.width ?: 0
        val height = media.height ?: 0
        return decoders.any { info ->
            if (info.supportedTypes.none { it.equals(videoMime, ignoreCase = true) }) return@any false
            val capabilities = info.getCapabilitiesForType(videoMime)
            (width == 0 || height == 0 || capabilities.videoCapabilities?.isSizeSupported(width, height) == true) &&
                capabilities.supportsBitDepth(videoMime, media.bitDepth)
        }
    }

    /** Most decoders take only 8-bit video, H.264 ones nearly always; the profiles they list say which take more. */
    private fun CodecCapabilities.supportsBitDepth(mime: String, bitDepth: Int?): Boolean {
        if (bitDepth == null || bitDepth <= 8) return true
        val profiles = TEN_BIT_PROFILES[mime].orEmpty()
        return bitDepth == 10 && profileLevels.any { it.profile in profiles }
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
        val TEN_BIT_PROFILES = mapOf(
            "video/avc" to setOf(CodecProfileLevel.AVCProfileHigh10),
            "video/hevc" to setOf(CodecProfileLevel.HEVCProfileMain10, CodecProfileLevel.HEVCProfileMain10HDR10, CodecProfileLevel.HEVCProfileMain10HDR10Plus),
            "video/av01" to setOf(CodecProfileLevel.AV1ProfileMain10, CodecProfileLevel.AV1ProfileMain10HDR10, CodecProfileLevel.AV1ProfileMain10HDR10Plus),
            "video/x-vnd.on2.vp9" to setOf(CodecProfileLevel.VP9Profile2, CodecProfileLevel.VP9Profile2HDR, CodecProfileLevel.VP9Profile2HDR10Plus),
        )
    }
}
