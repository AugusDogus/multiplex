package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import gg.multiplex.android.SyncStatus
import gg.multiplex.android.ui.theme.Multiplex

/** The room's sync state as a colored dot and one word, over the player. */
@Composable
fun SyncStatusLabel(sync: SyncStatus) {
    val palette = Multiplex.palette
    val color = when (sync) {
        SyncStatus.InSync -> palette.syncActive
        SyncStatus.Syncing, SyncStatus.Connecting, SyncStatus.Reconnecting -> palette.warning
        SyncStatus.Paused, SyncStatus.Gathering, SyncStatus.Connected -> palette.textSecondary
        SyncStatus.Offline -> palette.offline
    }
    Row(horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.quarter), verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.size(LinkDotSize).background(color, CircleShape))
        Text(sync.label, style = MaterialTheme.typography.labelMedium, color = color, maxLines = 1, softWrap = false)
    }
}

private val LinkDotSize = 8.dp
