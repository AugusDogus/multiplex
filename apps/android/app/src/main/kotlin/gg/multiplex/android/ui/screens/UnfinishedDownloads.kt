package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.style.TextOverflow
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.downloads.downloadStatus
import gg.multiplex.android.ui.theme.Multiplex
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

/** One of them: how far it is, a way to end it, and to go on when it stopped. */
@Composable
internal fun UnfinishedDownload(ticket: DownloadTicket, state: DownloadState, onResume: () -> Unit, onCancel: () -> Unit) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val item = ticket.record.item
    val title = listOfNotNull(item.grandparentTitle, item.title).joinToString(" · ")
    val fraction = when (state) {
        is DownloadState.Waiting -> state.fraction
        is DownloadState.Preparing -> state.fraction
        is DownloadState.Running -> state.fraction
        is DownloadState.Done, is DownloadState.Failed -> null
    }
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f).padding(vertical = spacing.half), verticalArrangement = Arrangement.spacedBy(spacing.quarter)) {
            Text(title, style = MaterialTheme.typography.labelLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            Text(
                downloadStatus(state),
                style = MaterialTheme.typography.bodySmall,
                color = if (state is DownloadState.Failed) palette.warning else palette.textSecondary,
            )
            if (fraction != null) LinearProgressIndicator(progress = { fraction }, Modifier.fillMaxWidth(), color = palette.accent, trackColor = palette.surface4, drawStopIndicator = {})
        }
        if (state is DownloadState.Failed || state is DownloadState.Waiting && state.why == DownloadState.Waiting.Why.Server) {
            IconButton(onResume) { Icon(Icons.Default.Refresh, "Try $title again", tint = palette.textPrimary) }
        }
        IconButton(onCancel) { Icon(Icons.Default.Close, "Cancel the download of $title", tint = palette.textPrimary) }
    }
}
