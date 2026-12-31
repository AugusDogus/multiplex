package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Modifier
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.ui.ServerScope
import gg.multiplex.android.ui.primitives.MultiplexTile
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.offline.DownloadRecord
import gg.multiplex.core.offline.ProgressQueue

/** A server that is out of reach, by what a download keeps of it. The pictures it sent before are found again on this device. */
internal fun storedServer(record: DownloadRecord): VerifiedServer = VerifiedServer(record.serverName, record.key.serverMachineId, "http://localhost", accessToken = "", local = false, relay = false)

/** How far [copy] was watched by what this device or its server last knew. */
internal fun ProgressQueue.applied(copy: DownloadState.Done): MediaItem = copy.item.copy(viewOffset = resume(copy.record.key)?.startMs ?: copy.item.viewOffset)

/** The finished downloads, which play without any server. */
@Composable
fun OfflineLibrary(viewModel: AppViewModel, copies: List<DownloadState.Done>, onBack: () -> Unit, player: @Composable () -> Unit) {
    val progress by viewModel.offlineProgress.collectAsStateWithLifecycle()
    val spacing = Multiplex.spacing
    val width = gridTileWidth()
    Column(Modifier.fillMaxSize().safeDrawingPadding(), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
        IconButton(onClick = onBack) { Icon(Icons.AutoMirrored.Filled.ArrowBack, "Back") }
        Text("Offline Downloads", style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary, modifier = Modifier.padding(horizontal = spacing.gutter))
        Box(Modifier.weight(1f)) {
            PosterGrid {
                items(copies, key = { it.file.absolutePath }) { copy ->
                    val local = LocalCopy(storedServer(copy.record), progress.applied(copy), copy.file.length())
                    ServerScope(viewModel, local.server) {
                        MultiplexTile(
                            MediaFacts.title(local.item),
                            MediaFacts.poster(local.item),
                            if (local.item.type == "episode") aspectForType("show") else aspectForType(local.item.type),
                            width,
                            onClick = { viewModel.openOffline(copy.record.key) },
                            lines = local.lines,
                            progress = local.item.progress,
                            onClickLabel = "Play",
                        )
                    }
                }
            }
        }
        player()
    }
}
