package gg.multiplex.android.ui.screens

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.pager.HorizontalPager
import androidx.compose.foundation.pager.rememberPagerState
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Close
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalDensity
import coil3.compose.AsyncImage
import coil3.compose.LocalPlatformContext
import coil3.request.ImageRequest
import coil3.request.allowHardware
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Lightbox
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.tokens.MultiplexTokens

/** Full-screen photo pager; images are server-transcoded to the viewport size. */
@Composable
fun LightboxOverlay(lightbox: Lightbox, viewModel: AppViewModel) {
    BackHandler(onBack = viewModel::closeLightbox)
    val pager = rememberPagerState(initialPage = lightbox.index) { lightbox.photos.size }
    val viewport = Multiplex.viewport
    val aspect = if (viewport.isExpanded) MultiplexTokens.Primitive.LightboxWide else MultiplexTokens.Primitive.LightboxStandard
    val (widthPx, heightPx) = with(LocalDensity.current) { viewport.width.toPx() to viewport.height.toPx() }
    Box(Modifier.fillMaxSize().background(Multiplex.palette.canvas)) {
        HorizontalPager(pager, Modifier.fillMaxSize()) { page ->
            val photo = lightbox.photos[page]
            Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                AsyncImage(
                    model = ImageRequest.Builder(LocalPlatformContext.current).data(viewModel.openLightboxUrl(lightbox.server, photo, widthPx, heightPx)).allowHardware(true).build(),
                    contentDescription = photo.title,
                    contentScale = ContentScale.Fit,
                    modifier = Modifier.fillMaxWidth().aspectRatio(aspect.ratio),
                )
            }
        }
        IconButton(onClick = viewModel::closeLightbox, modifier = Modifier.align(Alignment.TopEnd).safeDrawingPadding()) {
            Icon(Icons.Default.Close, "Close", tint = Multiplex.palette.textPrimary)
        }
        lightbox.photos.getOrNull(pager.currentPage)?.let {
            Text(it.title, style = MaterialTheme.typography.labelLarge, color = Multiplex.palette.textSecondary, modifier = Modifier.align(Alignment.BottomCenter).safeDrawingPadding().padding(Multiplex.spacing.gutter))
        }
    }
}
