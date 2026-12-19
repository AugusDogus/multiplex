package gg.multiplex.core.media

/**
 * The audio and subtitle streams chosen for a part, as PMS stores them (`PUT /library/parts/{id}`)
 * and the universal transcoder reads them. A null [subtitleStreamId] means subtitles are off; a
 * null [audioStreamId] leaves the server's audio choice alone.
 */
data class StreamSelection(val audioStreamId: Long?, val subtitleStreamId: Long?) {
    companion object {
        /** When Plex omits a selection, play the default or first audio stream and leave subtitles off. */
        fun of(part: Part?): StreamSelection {
            val audio = part?.streams(StreamKind.Audio).orEmpty()
            val effectiveAudio = audio.firstOrNull { it.selected } ?: audio.firstOrNull { it.default } ?: audio.firstOrNull()
            return StreamSelection(
                audioStreamId = effectiveAudio?.id,
                subtitleStreamId = part?.streams(StreamKind.Subtitle)?.firstOrNull { it.selected }?.id,
            )
        }
    }
}

/** This item with its first part's `selected` flags set to [selection]; other parts are untouched. */
fun MediaItem.withSelection(selection: StreamSelection): MediaItem {
    val first = media.firstOrNull() ?: return this
    val part = first.parts.firstOrNull() ?: return this
    val streams = part.streams.map { stream ->
        when (stream.kind) {
            StreamKind.Audio -> selection.audioStreamId?.let { stream.copy(selected = stream.id == it) } ?: stream
            StreamKind.Subtitle -> stream.copy(selected = stream.id == selection.subtitleStreamId)
            StreamKind.Video, null -> stream
        }
    }
    val parts = listOf(part.copy(streams = streams)) + first.parts.drop(1)
    return copy(media = listOf(first.copy(parts = parts)) + media.drop(1))
}
