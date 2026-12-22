package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.size
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Movie
import androidx.compose.material.icons.filled.MusicNote
import androidx.compose.material.icons.filled.Photo
import androidx.compose.material.icons.filled.Tv
import androidx.compose.material3.Icon
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.unit.dp
import coil3.compose.AsyncImage
import coil3.compose.LocalPlatformContext
import coil3.request.ImageRequest
import coil3.request.allowHardware
import coil3.request.crossfade
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.tokens.MultiplexAspect
import gg.multiplex.tokens.MultiplexTokens

private val FallbackIconSize = 32.dp
private const val FALLBACK_ALPHA = 0.4f

/** The glyph for a tile shape, as on Web: film for posters, music for squares, a TV for stills and channels. */
private fun fallbackIcon(aspect: MultiplexAspect): ImageVector = when (aspect) {
    MultiplexTokens.Primitive.TilePoster -> Icons.Default.Movie
    MultiplexTokens.Primitive.TileAlbum -> Icons.Default.MusicNote
    MultiplexTokens.Primitive.TilePhoto -> Icons.Default.Photo
    else -> Icons.Default.Tv
}

/**
 * Cropped artwork at [url]. A quiet media glyph holds its place until it has loaded, and stays when
 * there is no artwork or it fails, so a tile is never an anonymous slab. The glyph leaves once the
 * image is in, so it never shows through transparent channel logos.
 */
@Composable
fun MultiplexArtwork(url: String?, aspect: MultiplexAspect, contentDescription: String?, modifier: Modifier = Modifier) {
    var loaded by remember(url) { mutableStateOf(false) }
    Box(modifier, contentAlignment = Alignment.Center) {
        if (!loaded) {
            Icon(fallbackIcon(aspect), null, Modifier.size(FallbackIconSize), tint = Multiplex.palette.textTertiary.copy(alpha = FALLBACK_ALPHA))
        }
        if (url != null) {
            AsyncImage(
                model = ImageRequest.Builder(LocalPlatformContext.current)
                    .data(url)
                    .allowHardware(true)
                    .crossfade(MultiplexTokens.Motion.LiftMs)
                    .build(),
                contentDescription = contentDescription,
                contentScale = ContentScale.Crop,
                onSuccess = { loaded = true },
                modifier = Modifier.fillMaxSize(),
            )
        }
    }
}
