package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.outlined.DownloadForOffline
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.downloads.DownloadManager
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.ServerScope
import gg.multiplex.android.ui.primitives.MultiplexTile
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaReport
import gg.multiplex.core.offline.DownloadRecord
import gg.multiplex.core.offline.ProgressQueue

/** A server that is out of reach, by what a download keeps of it. The pictures it sent before are found again on this device. */
internal fun storedServer(record: DownloadRecord): VerifiedServer = VerifiedServer(record.serverName, record.key.serverMachineId, "http://localhost", accessToken = "", local = false, relay = false)

/** How far [copy] was watched by what this device or its server last knew. */
internal fun ProgressQueue.applied(copy: DownloadState.Done): MediaItem = copy.item.copy(viewOffset = resume(copy.record.key)?.startMs ?: copy.item.viewOffset)

/** A finished download: the server it came from, and what its file takes on this device. */
internal data class LocalCopy(val server: VerifiedServer, val item: MediaItem, val bytes: Long) {
    /** What stands under its title: the year, or the episode, and the size. */
    val lines: List<String> get() = linesWith(item, MediaReport.fileSize(bytes))
}

/** This profile's finished downloads from every connected server. */
@Composable
internal fun downloadedItems(home: Home, viewModel: AppViewModel): List<LocalCopy> {
    val states by viewModel.downloads.collectAsStateWithLifecycle()
    return remember(states, home.servers) {
        DownloadManager.completed(states, home.session.user.uuid).mapNotNull { copy ->
            home.servers.firstOrNull { it.machineIdentifier == copy.record.key.serverMachineId }?.let { LocalCopy(it, copy.item, copy.file.length()) }
        }
    }
}

/** What is on its way, then the finished downloads and what they take; those play from the copy on this device. */
@Composable
internal fun DownloadsScreen(home: Home, viewModel: AppViewModel) {
    val nav = LocalNavigator.current
    val width = gridTileWidth()
    val copies = downloadedItems(home, viewModel)
    val unfinished = unfinishedDownloads(home, viewModel)
    if (copies.isEmpty() && unfinished.isEmpty()) return NoDownloads()
    PosterGrid {
        if (unfinished.isNotEmpty()) fullRow("unfinished") { DownloadsHeading(UNDER_WAY) }
        items(unfinished, key = { (ticket, _) -> "unfinished/${ticket.key}" }) { (ticket, state) ->
            ServerScope(viewModel, home.servers.firstOrNull { it.machineIdentifier == ticket.key.serverMachineId } ?: storedServer(ticket.record)) {
                UnfinishedDownload(ticket, state, width, onResume = { viewModel.retryDownload(ticket) }, onCancel = { viewModel.cancelDownload(ticket.key) })
            }
        }
        if (copies.isNotEmpty()) fullRow("copies") { DownloadsHeading(ON_THIS_DEVICE, copies.sumOf { it.bytes }) }
        items(copies, key = { "${it.server.machineIdentifier}/${it.item.ratingKey}" }) { copy ->
            ServerScope(viewModel, copy.server) { ItemTile(copy.item, viewModel, width = width, lines = copy.lines, onClick = { nav.play(copy.server, copy.item) }) }
        }
    }
}

internal const val UNDER_WAY = "Downloading"
internal const val ON_THIS_DEVICE = "On This Device"

/** What the titles under it have in common, and the space they take. */
@Composable
private fun DownloadsHeading(title: String, bytes: Long? = null) = Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
    Text(title, Modifier.weight(1f).semantics { heading() }, style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary)
    if (bytes != null) Text(MediaReport.fileSize(bytes), style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary)
}

internal const val NO_DOWNLOADS = "No Downloads"

/** Says how to get one. */
@Composable
internal fun NoDownloads() = InTheMiddle {
    Column(Modifier.widthIn(max = NoteWidth), Arrangement.spacedBy(Multiplex.spacing.half), Alignment.CenterHorizontally) {
        Icon(Icons.Outlined.DownloadForOffline, null, Modifier.size(Multiplex.spacing.gutter * 2), tint = Multiplex.palette.textSecondary)
        Text(NO_DOWNLOADS, Modifier.semantics { heading() }, style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary)
        Text("Open the menu of a movie, an episode or a song and choose Download. It then plays here without a connection.", style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary, textAlign = TextAlign.Center)
    }
}

private val NoteWidth = 320.dp

/** The finished downloads while no server has answered, which play without any. */
@Composable
internal fun OfflineDownloads(viewModel: AppViewModel, copies: List<DownloadState.Done>) {
    if (copies.isEmpty()) return NoDownloads()
    val progress by viewModel.offlineProgress.collectAsStateWithLifecycle()
    val width = gridTileWidth()
    PosterGrid {
        fullRow("copies") { DownloadsHeading(ON_THIS_DEVICE, copies.sumOf { it.file.length() }) }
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
