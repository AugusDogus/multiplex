package gg.multiplex.android.ui.tv

import android.os.SystemClock
import androidx.activity.compose.BackHandler
import androidx.compose.animation.Crossfade
import androidx.compose.foundation.background
import androidx.compose.foundation.focusable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Pause
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.SkipNext
import androidx.compose.material.icons.filled.SkipPrevious
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.type
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import coil3.compose.AsyncImage
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Lightbox
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.MultiplexArtwork
import gg.multiplex.android.ui.primitives.formatClock
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.PictureAddress
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.delay

private const val TRANSPORT = "transport"
private const val CAPTION_MS = 3_000L
private const val STARTUP_MS = 3_000L

/** The song that is playing, large. Back leaves it playing; the menu leads here again. */
@Composable
internal fun TvMusicPlayer(viewModel: AppViewModel, nav: TvNavigator, active: Boolean) {
    val status by viewModel.engine.status.collectAsStateWithLifecycle()
    val opening by viewModel.opening.collectAsStateWithLifecycle()
    val song = (status as? PlaybackStatus.Active)?.takeIf { it.nowPlaying.track == MediaTrack.Audio }
    val focus = remember { TvFocus() }
    val palette = Multiplex.palette
    val type = MaterialTheme.typography
    BackHandler(enabled = active) { nav.musicOpen = false }
    LaunchedEffect(song == null, opening) {
        if (song == null && opening == null) {
            delay(STARTUP_MS)
            nav.musicOpen = false
        }
    }
    val items = listOfNotNull("previous", "play", "next".takeIf { song?.hasNext == true })
    LaunchedEffect(Unit) { focus.remember(FocusSpot(TRANSPORT, "play")) }
    val scrubbing = remember(song?.nowPlaying) { mutableStateOf<Scrub?>(null) }
    var scrub by scrubbing
    SettleScrub(scrubbing, song, viewModel::seek)
    // One the player has not been told about yet is taken back before Back leaves the page.
    BackHandler(enabled = active && scrub?.sent == false) { scrub = null }
    TvFocusScope(
        focus,
        listOfNotNull(FocusRow(SCRUBBER, listOf(SCRUBBER)).takeIf { song?.durationMs != null }, FocusRow(TRANSPORT, items, start = true)),
        active,
        Modifier.fillMaxSize(),
        onKey = { event ->
            val duration = song?.durationMs
            val sideways = event.key == Key.DirectionLeft || event.key == Key.DirectionRight
            if (duration == null || !sideways || focus.current?.row != SCRUBBER) return@TvFocusScope false
            if (event.type == KeyEventType.KeyDown) scrub = Scrub.step(scrub, song.positionAt(SystemClock.elapsedRealtime()), duration, event.key == Key.DirectionRight, event.nativeKeyEvent.eventTime, repeat = event.nativeKeyEvent.repeatCount > 0)
            true
        },
    ) {
        val cover = song?.nowPlaying?.artworkUrl?.let(PictureAddress::parse)
        TvBackdrop(Tv.px(0), MultiplexTokens.Primitive.HeroScrimOpacity) { width, height -> cover?.resized(width, height) }
        val art = Multiplex.viewport.height * ART_FRACTION
        Row(Modifier.fillMaxSize().padding(horizontal = Tv.inset), Arrangement.spacedBy(Tv.gap * 3), Alignment.CenterVertically) {
            Box(Modifier.size(art).clip(Tv.panelShape).background(palette.surface2)) { MultiplexArtwork(song?.nowPlaying?.artworkUrl, MultiplexTokens.Primitive.TileAlbum, contentDescription = null, modifier = Modifier.fillMaxSize()) }
            Column(Modifier.weight(1f), Arrangement.spacedBy(Tv.gap)) {
                Column(verticalArrangement = Arrangement.spacedBy(Tv.quarter)) {
                    Text(song?.nowPlaying?.title.orEmpty(), style = type.displaySmall, color = palette.textPrimary, maxLines = 2, overflow = TextOverflow.Ellipsis)
                    song?.nowPlaying?.subtitle?.let { Text(it, style = type.headlineMedium, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis) }
                }
                // Its place is held while the song loads, so the buttons under it stay where they are.
                Box(Modifier.fillMaxWidth().height(Tv.railItem)) {
                    if (song != null) {
                        Scrubber(song, null, scrub, song.durationMs, onToggle = { viewModel.setPaused(!song.paused, song.positionMs) }, onCommit = {
                            scrub?.takeUnless { it.sent }?.let { viewModel.seek(it.targetMs) }
                            scrub = null
                        }, Modifier, showsState = false)
                    }
                }
                Row(horizontalArrangement = Arrangement.spacedBy(Tv.gap), verticalAlignment = Alignment.CenterVertically) {
                    Transport("previous", "Previous", Icons.Default.SkipPrevious, viewModel.engine::skipPrevious)
                    val paused = song?.paused == true
                    Transport("play", if (paused) "Play" else "Pause", if (paused) Icons.Default.PlayArrow else Icons.Default.Pause, busy = song == null || song.buffering, onClick = { song?.let { viewModel.setPaused(!it.paused, it.positionMs) } })
                    if (song?.hasNext == true) Transport("next", "Next", Icons.Default.SkipNext, viewModel.engine::skipNext)
                }
                song?.error?.let { Text(it.message(), style = type.bodyMedium, color = palette.warning) }
            }
        }
    }
}

private const val ART_FRACTION = 0.56f

@Composable
private fun Transport(item: String, label: String, icon: ImageVector, onClick: () -> Unit, busy: Boolean = false) {
    TvPressable(FocusSpot(TRANSPORT, item), onClick, Modifier.semantics { contentDescription = label }) {
        Box(Modifier.size(Tv.action + Tv.gap), contentAlignment = Alignment.Center) { if (busy) BusySpinner(Modifier.size(Tv.railItem)) else Icon(icon, null, Modifier.size(Tv.railItem)) }
    }
}

/** Photos one at a time, filling the screen. Left and right move between them. */
@Composable
internal fun TvPhotoViewer(lightbox: Lightbox, viewModel: AppViewModel) {
    val focus = remember { TvFocus() }
    var index by remember(lightbox) { mutableIntStateOf(lightbox.index) }
    var caption by remember { mutableStateOf(true) }
    val photo = lightbox.photos.getOrNull(index)
    val palette = Multiplex.palette
    BackHandler(onBack = viewModel::closeLightbox)
    LaunchedEffect(index, caption) {
        delay(CAPTION_MS)
        caption = false
    }
    TvFocusScope(
        focus,
        listOf(FocusRow("photo", listOf("photo"))),
        active = true,
        Modifier.fillMaxSize().background(palette.canvas),
        onKey = { event ->
            val step = when (event.key) {
                Key.DirectionLeft, Key.MediaPrevious -> -1
                Key.DirectionRight, Key.MediaNext -> 1
                Key.DirectionCenter, Key.Enter -> 0
                else -> return@TvFocusScope false
            }
            if (event.type == KeyEventType.KeyDown) {
                index = (index + step).coerceIn(0, lightbox.photos.lastIndex.coerceAtLeast(0))
                caption = true
            }
            true
        },
    ) {
        Box(Modifier.fillMaxSize().focusSpot("photo", "photo").focusable().semantics { contentDescription = photo?.title ?: "Photo" }) {
            val (width, height) = with(LocalDensity.current) { Multiplex.viewport.width.toPx() to Multiplex.viewport.height.toPx() }
            Crossfade(photo, animationSpec = Multiplex.fadeSpec(), label = "photo") { shown ->
                if (shown != null) AsyncImage(viewModel.openLightboxUrl(lightbox.server, shown, width, height), null, Modifier.fillMaxSize(), contentScale = ContentScale.Fit)
            }
            if (caption && photo != null) {
                Row(
                    Modifier.align(Alignment.BottomStart).padding(start = Tv.safeX, bottom = Tv.safeY).background(palette.canvas.copy(alpha = MultiplexTokens.Primitive.HeroScrimOpacity), Tv.panelShape).padding(horizontal = Tv.gap, vertical = Tv.half),
                    Arrangement.spacedBy(Tv.gap),
                ) {
                    Text(photo.title, style = MaterialTheme.typography.titleSmall, color = palette.textPrimary, maxLines = 1)
                    Text("${index + 1} of ${lightbox.photos.size}", style = MaterialTheme.typography.titleSmall, color = palette.textSecondary, maxLines = 1)
                }
            }
        }
    }
}
