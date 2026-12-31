package gg.multiplex.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import gg.multiplex.android.ui.primitives.MultiplexArtwork
import gg.multiplex.android.ui.primitives.TileProgress
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaItem
import gg.multiplex.tokens.MultiplexAspect
import gg.multiplex.tokens.MultiplexTokens

/** The shape of the picture before [item] in a playlist of videos: a poster, or a still of an episode. Null for a song. */
internal fun rowAspect(item: MediaItem): MultiplexAspect? = when (item.type) {
    "movie" -> MultiplexTokens.Primitive.TilePoster
    "episode", "clip" -> MultiplexTokens.Primitive.TileStill
    else -> null
}

internal fun rowPicture(item: MediaItem): String? = if (item.type == "movie") MediaFacts.poster(item) else item.thumb ?: MediaFacts.backdrop(item)

/** The picture at [url] with how far [item] was watched along its bottom. */
@Composable
internal fun BoxScope.RowPicture(item: MediaItem, aspect: MultiplexAspect, url: String?) {
    Box(Modifier.matchParentSize().background(Multiplex.palette.surface3))
    MultiplexArtwork(url, aspect, contentDescription = null, modifier = Modifier.matchParentSize())
    item.progress?.takeIf { it > 0f }?.let { TileProgress(it, Modifier.align(Alignment.BottomCenter)) }
}
