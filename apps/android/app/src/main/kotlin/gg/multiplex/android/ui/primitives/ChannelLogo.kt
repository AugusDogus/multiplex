package gg.multiplex.android.ui.primitives

import android.graphics.Bitmap
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Tv
import androidx.compose.material3.Icon
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.luminance
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.Dp
import coil3.Image
import coil3.compose.AsyncImage
import coil3.request.ImageRequest
import coil3.request.allowHardware
import coil3.toBitmap
import gg.multiplex.android.ui.LocalKnownServers
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/**
 * A channel's logo, whole and in its own shape, in a box that is the same for every channel. A logo
 * on a clear background that would vanish on the box gets a box of the opposite shade.
 */
@Composable
internal fun ChannelLogo(server: VerifiedServer, path: String?, width: Dp, height: Dp, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val context = LocalContext.current
    val density = LocalDensity.current
    val reached = LocalKnownServers.current[server.machineIdentifier] ?: server
    val url = remember(reached, path, width, height, density) { path?.let { with(density) { LibraryClient.titleArtUrl(reached, it, width.toPx(), height.toPx()) } } }
    var image by remember(url, LocalReturns.current) { mutableStateOf<Image?>(null) }
    val box = palette.surface3
    val opposite = palette.textPrimary
    val plate by produceState(box, image, box, opposite) {
        val shown = image
        value = if (shown == null) box else withContext(Dispatchers.Default) { plateFor(pixels(shown.toBitmap()), box, opposite) }
    }
    Box(modifier.size(width, height).clip(Multiplex.tileShape).background(plate), Alignment.Center) {
        if (image == null) Icon(Icons.Default.Tv, null, Modifier.fillMaxHeight(FALLBACK_SHARE), tint = palette.textTertiary)
        if (url != null) {
            AsyncImage(
                remember(url, context) { ImageRequest.Builder(context).data(url).allowHardware(false).build() },
                contentDescription = null,
                contentScale = ContentScale.Fit,
                onSuccess = { image = it.result.image },
                modifier = Modifier.fillMaxSize().padding(Multiplex.spacing.quarter),
            )
        }
    }
}

private const val FALLBACK_SHARE = 0.6f

private fun pixels(bitmap: Bitmap): IntArray = IntArray(bitmap.width * bitmap.height).also { bitmap.getPixels(it, 0, bitmap.width, 0, 0, bitmap.width, bitmap.height) }

/** How much brighter one of two shades has to be for a shape to show on the other. */
private const val LEAST_CONTRAST = 2f
private const val OPAQUE = 0x80

/** The shade more of a logo's [pixels] show on: [box] unless most would vanish there and fewer do on [opposite]. */
internal fun plateFor(pixels: IntArray, box: Color, opposite: Color): Color {
    val ink = pixels.filter { it ushr 24 >= OPAQUE }
    // A logo with a background of its own needs no other.
    if (ink.isEmpty() || ink.size == pixels.size) return box
    fun lost(shade: Color): Int {
        val under = shade.luminance() + CONTRAST_FLOOR
        return ink.count { pixel ->
            val over = Color(pixel).copy(alpha = 1f).luminance() + CONTRAST_FLOOR
            maxOf(over, under) / minOf(over, under) < LEAST_CONTRAST
        }
    }
    val lost = lost(box)
    return if (lost * 2 > ink.size && lost(opposite) < lost) opposite else box
}

/** What WCAG adds to both luminances. */
private const val CONTRAST_FLOOR = 0.05f
