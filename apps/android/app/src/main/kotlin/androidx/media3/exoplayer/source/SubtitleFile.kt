package androidx.media3.exoplayer.source

import androidx.annotation.OptIn
import androidx.media3.common.Format
import androidx.media3.common.MediaItem
import androidx.media3.common.MimeTypes
import androidx.media3.common.util.UnstableApi
import androidx.media3.datasource.DataSource
import androidx.media3.extractor.ExtractorsFactory
import androidx.media3.extractor.text.DefaultSubtitleParserFactory
import androidx.media3.extractor.text.SubtitleExtractor

/**
 * A subtitle file next to a video, as [DefaultMediaSourceFactory] adds it: loaded only once it is
 * chosen, so that neither it nor its failure holds the video up. In Media3's package because that
 * switch is open to nobody else.
 */
@OptIn(UnstableApi::class)
internal fun subtitleFile(data: DataSource.Factory, file: MediaItem.SubtitleConfiguration): MediaSource {
    val parsers = DefaultSubtitleParserFactory()
    val format = Format.Builder().setId(file.id).setSampleMimeType(file.mimeType).setLanguage(file.language).setLabel(file.label)
        .setSelectionFlags(file.selectionFlags).setRoleFlags(file.roleFlags).build()
    val cues = format.buildUpon().setSampleMimeType(MimeTypes.APPLICATION_MEDIA3_CUES).setCodecs(format.sampleMimeType)
        .setCueReplacementBehavior(parsers.getCueReplacementBehavior(format)).build()
    return ProgressiveMediaSource.Factory(data, ExtractorsFactory { arrayOf(SubtitleExtractor(parsers.create(format), null)) })
        .enableLazyLoadingWithSingleTrack(SubtitleExtractor.TRACK_ID, cues)
        .createMediaSource(MediaItem.fromUri(file.uri))
}
