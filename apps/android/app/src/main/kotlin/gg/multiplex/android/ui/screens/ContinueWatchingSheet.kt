package gg.multiplex.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Replay
import androidx.compose.material3.Button
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.LocalServer
import gg.multiplex.android.ui.primitives.ButtonLabel
import gg.multiplex.android.ui.primitives.MultiplexBadge
import gg.multiplex.android.ui.primitives.MultiplexOptions
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaItem
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** Continue Watching's options on a touch screen: what it is, how far along, then Resume, Start Over, Details and Remove. */
@Composable
internal fun ContinueWatchingSheet(item: MediaItem, viewModel: AppViewModel, onDismiss: () -> Unit) {
    val nav = LocalNavigator.current
    val server = LocalServer.current
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val left = timeLeft(item)
    val progress = item.progress?.takeIf { it > 0f }
    val watched = MediaFacts.lastWatched(item, System.currentTimeMillis()) { SimpleDateFormat("MMM d", Locale.getDefault()).format(Date(it)) }
    MultiplexOptions(onDismiss) {
        Column(
            Modifier.verticalScroll(rememberScrollState()).padding(start = spacing.gutter, end = spacing.gutter, bottom = spacing.gutter),
            verticalArrangement = Arrangement.spacedBy(spacing.gutter),
        ) {
            Row(horizontalArrangement = Arrangement.spacedBy(spacing.half + spacing.quarter), verticalAlignment = Alignment.CenterVertically) {
                Poster(item, minOf(Multiplex.viewport.width * THUMB_FRACTION, MaxThumb))
                Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(spacing.quarter)) {
                    FlowRow(horizontalArrangement = Arrangement.spacedBy(spacing.quarter), verticalArrangement = Arrangement.spacedBy(spacing.quarter)) {
                        MediaFacts.chips(item).forEach { MultiplexBadge(it) }
                    }
                    Text(MediaFacts.title(item), style = MaterialTheme.typography.titleLarge, color = palette.textPrimary, maxLines = 3, overflow = TextOverflow.Ellipsis, modifier = Modifier.semantics { heading() })
                    MediaFacts.secondaryTitle(item)?.let { Text(it, style = MaterialTheme.typography.bodyMedium, color = palette.textPrimary, maxLines = 2, overflow = TextOverflow.Ellipsis) }
                    watched?.let { Text(it, style = MaterialTheme.typography.bodySmall, color = palette.textSecondary) }
                }
            }
            if (progress != null) {
                Column(
                    Modifier.fillMaxWidth().clip(Multiplex.sheetShape).background(palette.surface3).padding(spacing.half + spacing.quarter),
                    verticalArrangement = Arrangement.spacedBy(spacing.half),
                ) {
                    Row {
                        Text(left ?: "In progress", style = MaterialTheme.typography.titleSmall, color = palette.textPrimary, modifier = Modifier.weight(1f))
                        Text("${(progress * 100).toInt()}%", style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary)
                    }
                    LinearProgressIndicator({ progress }, Modifier.fillMaxWidth(), color = palette.accent, trackColor = palette.surface4, drawStopIndicator = {})
                }
            }
            item.summary?.takeIf(String::isNotBlank)?.let {
                Text(it, style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary, maxLines = 3, overflow = TextOverflow.Ellipsis)
            }
            Column(verticalArrangement = Arrangement.spacedBy(spacing.quarter)) {
                Button(onClick = { onDismiss(); nav.play(server, item) }, modifier = Modifier.fillMaxWidth()) {
                    ButtonLabel(if (progress != null) "Resume" else "Play", Icons.Default.PlayArrow)
                }
                Row(horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                    if (progress != null) {
                        OutlinedButton(onClick = { onDismiss(); nav.play(server, item, startMs = 0) }, modifier = Modifier.weight(1f)) { ButtonLabel("Start Over", Icons.Default.Replay) }
                    }
                    OutlinedButton(onClick = { onDismiss(); nav.open(server, item) }, modifier = Modifier.weight(1f)) { ButtonLabel("Details", Icons.AutoMirrored.Filled.KeyboardArrowRight) }
                }
                TextButton(onClick = { onDismiss(); viewModel.removeFromContinueWatching(server, item) }, modifier = Modifier.fillMaxWidth()) { Text(REMOVE_FROM_CONTINUE_WATCHING) }
            }
            Text(
                listOfNotNull(item.librarySectionTitle, server.name).joinToString(" · "),
                style = MaterialTheme.typography.bodySmall,
                color = palette.textSecondary,
                textAlign = TextAlign.Center,
                modifier = Modifier.fillMaxWidth(),
            )
        }
    }
}

private const val THUMB_FRACTION = 0.2f
private val MaxThumb = 112.dp
