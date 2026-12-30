package gg.multiplex.android

import android.net.Uri
import androidx.annotation.OptIn
import androidx.media3.common.C
import androidx.media3.common.DataReader
import androidx.media3.common.Format
import androidx.media3.common.util.ParsableByteArray
import androidx.media3.common.util.TimestampAdjuster
import androidx.media3.common.util.UnstableApi
import androidx.media3.exoplayer.analytics.PlayerId
import androidx.media3.exoplayer.hls.HlsExtractorFactory
import androidx.media3.exoplayer.hls.HlsMediaChunkExtractor
import androidx.media3.extractor.DefaultExtractorInput
import androidx.media3.extractor.ExtractorInput
import androidx.media3.extractor.ExtractorOutput
import androidx.media3.extractor.SeekMap
import androidx.media3.extractor.TrackOutput
import gg.multiplex.android.playback.PieceClock
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

/** Each `read` gives one sample with the next of [stamps], by the clock it was handed. */
@OptIn(UnstableApi::class)
private class Pieces(private val stamps: ArrayDeque<Double>) : HlsExtractorFactory {
    override fun createExtractor(uri: Uri, format: Format, captions: List<Format>?, clock: TimestampAdjuster, headers: Map<String, List<String>>, input: ExtractorInput, player: PlayerId): HlsMediaChunkExtractor =
        Piece(clock)

    private inner class Piece(private val clock: TimestampAdjuster) : HlsMediaChunkExtractor {
        private lateinit var track: TrackOutput
        override fun init(output: ExtractorOutput) { track = output.track(0, C.TRACK_TYPE_VIDEO) }
        override fun read(input: ExtractorInput): Boolean {
            track.sampleMetadata(clock.adjustSampleTimestamp(us(stamps.removeFirst())), 0, 0, 0, null)
            return true
        }
        override fun isPackedAudioExtractor() = false
        override fun isReusable() = false
        override fun recreate(): HlsMediaChunkExtractor = Piece(clock)
        override fun onTruncatedSegmentParsed() = Unit
    }
}

private fun us(seconds: Double) = (seconds * 1_000_000).toLong()

@OptIn(UnstableApi::class)
@RunWith(RobolectricTestRunner::class)
class PieceClockTest {
    private val input = DefaultExtractorInput(DataReader { _, _, _ -> C.RESULT_END_OF_INPUT }, 0, 0)

    /** Where the player puts samples with [stamps], one a piece, when the first piece is listed at [listed]. */
    private fun shown(listed: Double, vararg stamps: Double): List<Double> {
        val times = mutableListOf<Double>()
        val output = object : ExtractorOutput {
            override fun track(id: Int, type: Int) = object : TrackOutput {
                override fun format(format: Format) = Unit
                override fun sampleData(input: DataReader, length: Int, allowEndOfInput: Boolean, part: Int) = length
                override fun sampleData(data: ParsableByteArray, length: Int, part: Int) = Unit
                override fun sampleMetadata(timeUs: Long, flags: Int, size: Int, offset: Int, cryptoData: TrackOutput.CryptoData?) {
                    times += timeUs / 1e6
                }
            }
            override fun endTracks() = Unit
            override fun seekMap(seekMap: SeekMap) = Unit
        }
        // As Media3 does for the first piece after an opening or a jump, and then for each one after it.
        val clock = TimestampAdjuster(TimestampAdjuster.MODE_SHARED)
        var piece: HlsMediaChunkExtractor? = null
        for (index in stamps.indices) {
            clock.sharedInitializeOrWait(true, us(listed + index * 10), 0)
            val next = piece?.recreate()
                ?: PieceClock(Pieces(ArrayDeque(stamps.toList()))).createExtractor(Uri.EMPTY, Format.Builder().build(), null, clock, emptyMap(), input, PlayerId.UNSET)
            next.init(output)
            next.read(input)
            piece = next
        }
        return times
    }

    @Test
    fun `a piece is where its own time stamps say, whatever the playlist says`() {
        assertEquals(listOf(3154.35, 3165.5, 3174.0), shown(listed = 3160.0, 3164.35, 3175.5, 3184.0))
        assertEquals("one that starts late, after a jump", listOf(52.5), shown(listed = 50.0, 62.5))
        assertEquals("from the beginning", listOf(0.0, 11.0), shown(listed = 0.0, 10.0, 21.0))
    }

    @Test
    fun `a stream that keeps some other time stays at the playlist's`() {
        assertEquals(listOf(600.0, 602.0), shown(listed = 600.0, 1.4, 3.4))
    }
}
