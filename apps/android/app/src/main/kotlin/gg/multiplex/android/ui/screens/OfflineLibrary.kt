package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Modifier
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.ui.primitives.formatClock
import gg.multiplex.android.ui.theme.Multiplex

/** No remote artwork, metadata queries or server selection are needed to browse these files. */
@Composable
fun OfflineLibrary(viewModel: AppViewModel, copies: List<DownloadState.Done>, onBack: () -> Unit, player: @Composable () -> Unit) {
    val progress by viewModel.offlineProgress.collectAsStateWithLifecycle()
    val spacing = Multiplex.spacing
    Column(Modifier.fillMaxSize().safeDrawingPadding(), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
        IconButton(onClick = onBack) { Icon(Icons.AutoMirrored.Filled.ArrowBack, "Back") }
        Text("Offline Downloads", style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary, modifier = Modifier.padding(horizontal = spacing.gutter))
        LazyColumn(Modifier.weight(1f)) {
            items(copies, key = { it.file.absolutePath }) { copy ->
                val record = copy.record
                val item = record.item
                val resume = progress.resume(record.key)
                val position = resume?.positionMs ?: item.viewOffset
                val subtitle = listOfNotNull(
                    record.serverName, episodeNumber(item), position?.takeIf { it > 0 }?.let { "Resume ${formatClock(it)}" },
                ).joinToString(" · ")
                ListItem(
                    onClick = { viewModel.openOffline(record.key) },
                    leadingContent = { Icon(Icons.Default.PlayArrow, "Play") },
                    supportingContent = { Text(subtitle) },
                ) { Text(listOfNotNull(item.grandparentTitle, item.title).joinToString(" · ")) }
            }
        }
        player()
    }
}
