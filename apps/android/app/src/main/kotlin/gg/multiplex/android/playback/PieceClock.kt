package gg.multiplex.android.playback

import android.net.Uri
import androidx.annotation.OptIn
import androidx.media3.common.Format
import androidx.media3.common.MediaItem
import androidx.media3.common.util.TimestampAdjuster
import androidx.media3.common.util.UnstableApi
import androidx.media3.datasource.DataSource
import androidx.media3.exoplayer.analytics.PlayerId
import androidx.media3.exoplayer.hls.DefaultHlsExtractorFactory
import androidx.media3.exoplayer.hls.HlsExtractorFactory
import androidx.media3.exoplayer.hls.HlsMediaChunkExtractor
import androidx.media3.exoplayer.hls.HlsMediaSource
import androidx.media3.exoplayer.source.DefaultMediaSourceFactory
import androidx.media3.exoplayer.source.MediaSource
import androidx.media3.exoplayer.source.MergingMediaSource
import androidx.media3.exoplayer.source.subtitleFile
import androidx.media3.exoplayer.upstream.LoadErrorHandlingPolicy
import androidx.media3.extractor.ExtractorInput
import androidx.media3.extractor.ExtractorOutput
import androidx.media3.extractor.ForwardingTrackOutput
import androidx.media3.extractor.TrackOutput
import gg.multiplex.core.playback.PlaybackPlanner
import kotlin.math.abs

/**
 * Reads where in the film a piece is from the time stamps in it. Video the server sends as it is can
 * only be cut at some of its pictures, so a piece starts seconds before or after the time in the
 * playlist. Media3 takes the playlist's word for the first piece after each opening and each jump, and
 * its clock would be off by that much, and with it subtitles, Skip Intro, the saved place and rooms.
 */
@OptIn(UnstableApi::class)
class PieceClock(private val extractors: HlsExtractorFactory = DefaultHlsExtractorFactory()) : HlsExtractorFactory by extractors {
    override fun createExtractor(
        uri: Uri,
        format: Format,
        captions: List<Format>?,
        listed: TimestampAdjuster,
        headers: Map<String, List<String>>,
        input: ExtractorInput,
        player: PlayerId,
    ): HlsMediaChunkExtractor {
        val stamps = TimestampAdjuster(TimestampAdjuster.MODE_NO_OFFSET)
        return Timed(extractors.createExtractor(uri, format, captions, stamps, headers, input, player), listed)
    }

    /** [listed] pins the first sample it is given to the playlist's time, and has to be told of each one. */
    private class Timed(private val extractor: HlsMediaChunkExtractor, private val listed: TimestampAdjuster) : HlsMediaChunkExtractor by extractor {
        override fun init(output: ExtractorOutput) = extractor.init(object : ExtractorOutput by output {
            override fun track(id: Int, type: Int): TrackOutput = object : ForwardingTrackOutput(output.track(id, type)) {
                override fun sampleMetadata(timeUs: Long, flags: Int, size: Int, offset: Int, cryptoData: TrackOutput.CryptoData?) =
                    super.sampleMetadata(filmTime(timeUs), flags, size, offset, cryptoData)
            }
        })

        private fun filmTime(stampUs: Long): Long {
            val listedUs = listed.adjustSampleTimestamp(stampUs)
            val ownUs = stampUs - PLEX_START_US
            return if (abs(ownUs - listedUs) < NEAR_US) ownUs else listedUs
        }

        override fun recreate(): HlsMediaChunkExtractor = Timed(extractor.recreate(), listed)
    }

    private companion object {
        /** Plex starts the time stamps of every film here, so that none is ever below zero. */
        const val PLEX_START_US = 10_000_000L

        /** More than a piece can be off. A stream further away keeps some other time. */
        const val NEAR_US = 30_000_000L
    }
}

/** Media3's own sources, but for films and episodes the server converts: those go by [PieceClock]. [patience] is how each of them loads. */
@OptIn(UnstableApi::class)
class StreamSources(private val data: DataSource.Factory, private val patience: (MediaItem) -> LoadErrorHandlingPolicy) : MediaSource.Factory by DefaultMediaSourceFactory(data) {
    private val usual = DefaultMediaSourceFactory(data)
    private val copied = HlsMediaSource.Factory(data).setExtractorFactory(PieceClock())

    override fun createMediaSource(item: MediaItem): MediaSource {
        val stream = item.localConfiguration
        val loads = patience(item)
        if (stream == null || !PlaybackPlanner.tellsFilmTime(stream.uri.toString())) return usual.setLoadErrorHandlingPolicy(loads).createMediaSource(item)
        val video = copied.setLoadErrorHandlingPolicy(loads).createMediaSource(item)
        val files = stream.subtitleConfigurations.map { subtitleFile(data, it) }
        return if (files.isEmpty()) video else MergingMediaSource(video, *files.toTypedArray())
    }
}
