package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.downloads.downloadStatus
import gg.multiplex.android.ui.primitives.MultiplexTile
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.offline.DownloadTicket

/** This profile's downloads that are under way, waiting or stopped, in the order they run. */
@Composable
internal fun unfinishedDownloads(home: Home, viewModel: AppViewModel): List<Pair<DownloadTicket, DownloadState>> {
    val tickets by viewModel.openDownloads.collectAsStateWithLifecycle()
    val states by viewModel.downloads.collectAsStateWithLifecycle()
    return remember(tickets, states, home.session.user.uuid) {
        tickets.filter { it.key.profileUuid == home.session.user.uuid }.mapNotNull { ticket -> states[ticket.key]?.let { ticket to it } }
    }
}

/** What stands under the poster of a download that is not finished: that it failed, and its menu says why, or how far it is. */
internal fun shortStatus(state: DownloadState): String = if (state is DownloadState.Failed) "Download failed" else downloadStatus(state)

/** One of them: its poster and how far it is. Pressing it opens the way to go on when it stopped, and to end it. */
@Composable
internal fun UnfinishedDownload(ticket: DownloadTicket, state: DownloadState, width: Dp, onResume: () -> Unit, onCancel: () -> Unit) {
    val palette = Multiplex.palette
    val type = MaterialTheme.typography
    val item = ticket.record.item
    val title = MediaFacts.title(item)
    var menu by remember(ticket.key) { mutableStateOf(false) }
    val failed = state is DownloadState.Failed
    Box {
        Column {
            MultiplexTile(
                title,
                MediaFacts.poster(item),
                if (item.type == "episode") aspectForType("show") else aspectForType(item.type),
                width,
                onClick = { menu = true },
                lines = MediaFacts.cardLines(item),
                progress = state.progress,
                menu = { CardMenuButton(title) { menu = true } },
                onClickLabel = MORE_ACTIONS,
            )
            // Both lines are always there, or what is below would move each time it says something else.
            Text(shortStatus(state), Modifier.width(width), style = type.labelMedium, color = if (failed) palette.warning else palette.textSecondary, minLines = 2, maxLines = 2, overflow = TextOverflow.Ellipsis)
        }
        Box(Modifier.align(Alignment.TopEnd).size(MenuTarget)) {
            DropdownMenu(menu, { menu = false }, shape = Multiplex.sheetShape) {
                if (failed) Text(downloadStatus(state), Modifier.widthIn(max = MenuWidth).padding(horizontal = Multiplex.spacing.half + Multiplex.spacing.quarter, vertical = Multiplex.spacing.half), style = type.bodyMedium, color = palette.warning)
                if (state.canRetry) DropdownMenuItem({ Text("Try Again") }, { menu = false; onResume() }, leadingIcon = { Icon(Icons.Default.Refresh, null) })
                DropdownMenuItem({ Text(ItemAction.CancelDownload.label) }, { menu = false; onCancel() }, leadingIcon = { Icon(ItemAction.CancelDownload.icon, null) })
            }
        }
    }
}

private val MenuWidth = 260.dp
