package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.Logout
import androidx.compose.material.icons.filled.Fullscreen
import androidx.compose.material.icons.filled.PersonAdd
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import gg.multiplex.android.RoomStart
import gg.multiplex.android.SyncStatus
import gg.multiplex.android.WatchTogether
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.syncplay.Seat
import gg.multiplex.tokens.MultiplexTokens

/**
 * The Watch Together room sheet, from Home or the player: who is here, then what to do. The host's
 * Start unlocks once everyone present is ready (as on Web and Desktop). Readiness is SyncPlay's
 * automatic `Set.ready` buffer signal, reported by [gg.multiplex.android.AppViewModel]; seats only
 * show it. [onWatch] is null where the player is already on screen or the room has no video.
 */
@Composable
fun MultiplexRoom(
    title: String,
    snapshot: RoomSnapshot,
    sync: SyncStatus,
    hostUsername: String?,
    onStart: () -> Unit,
    onWatch: (() -> Unit)?,
    onInvite: () -> Unit,
    onLeave: () -> Unit,
) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val localUsername = snapshot.machine.localDeviceId
    val start = WatchTogether.start(snapshot, hostUsername)
    Column(
        Modifier.fillMaxWidth().verticalScroll(rememberScrollState()).padding(start = spacing.gutter, end = spacing.gutter, bottom = spacing.gutter),
        verticalArrangement = Arrangement.spacedBy(spacing.gutter),
    ) {
        Column(verticalArrangement = Arrangement.spacedBy(spacing.quarter)) {
            Text(title, style = MaterialTheme.typography.titleLarge, color = palette.textPrimary, maxLines = 3, overflow = TextOverflow.Ellipsis)
            SyncStatusLabel(sync)
        }
        if (snapshot.seats.isNotEmpty()) {
            Column(verticalArrangement = Arrangement.spacedBy(spacing.half)) {
                snapshot.seats.values.forEach { seat ->
                    SeatView(seat, isLocal = seat.username == localUsername, isHost = seat.username == hostUsername)
                }
            }
        }
        Column(verticalArrangement = Arrangement.spacedBy(spacing.half)) {
            Text(WatchTogether.startHint(start), style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary)
            Row(horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                if (start != RoomStart.WaitingForHost) {
                    Button(onClick = onStart, enabled = start == RoomStart.Ready, modifier = Modifier.weight(1f)) { ButtonLabel("Start", Icons.Default.PlayArrow) }
                }
                if (onWatch != null) {
                    FilledTonalButton(onClick = onWatch, modifier = Modifier.weight(1f)) { ButtonLabel("Open player", Icons.Default.Fullscreen) }
                }
            }
            Row(horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                OutlinedButton(onClick = onInvite, modifier = Modifier.weight(1f)) { ButtonLabel("Invite Friends", Icons.Default.PersonAdd) }
                TextButton(onClick = onLeave, colors = ButtonDefaults.textButtonColors(contentColor = palette.warning), modifier = Modifier.weight(1f)) {
                    ButtonLabel("Leave Room", Icons.AutoMirrored.Filled.Logout)
                }
            }
        }
    }
}

/** The room's sync state as a colored dot and one word, in the room and over the player. */
@Composable
fun SyncStatusLabel(sync: SyncStatus) {
    val palette = Multiplex.palette
    val color = when (sync) {
        SyncStatus.InSync -> palette.syncActive
        SyncStatus.Syncing, SyncStatus.Connecting, SyncStatus.Reconnecting -> palette.warning
        SyncStatus.Paused, SyncStatus.Connected -> palette.textSecondary
        SyncStatus.Offline -> palette.offline
    }
    Row(horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.quarter), verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.size(LinkDotSize).background(color, CircleShape))
        Text(sync.label, style = MaterialTheme.typography.labelMedium, color = color, maxLines = 1, softWrap = false)
    }
}

private val LinkDotSize = 8.dp

@Composable
private fun SeatView(seat: Seat, isLocal: Boolean, isHost: Boolean) {
    val palette = Multiplex.palette
    val avatar = Multiplex.viewport.vh(MultiplexTokens.Primitive.RoomAvatarVh)
    val status = WatchTogether.seatStatus(seat.isReady)
    val ring = when (seat.isReady) {
        true -> palette.syncActive
        false -> palette.warning
        null -> palette.offline
    }
    Row(horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.half), verticalAlignment = Alignment.CenterVertically) {
        Box(
            Modifier.size(avatar).clip(CircleShape).background(if (isHost) palette.host else palette.surface4)
                .border(MultiplexTokens.Focus.OutlineWidth, ring, CircleShape),
            contentAlignment = Alignment.Center,
        ) {
            Text(seat.username.take(1).uppercase(), style = MaterialTheme.typography.titleMedium, color = if (isHost) palette.onState else palette.textPrimary)
        }
        Column(Modifier.weight(1f)) {
            Text(seat.username, style = MaterialTheme.typography.bodyMedium, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            if (isLocal) Text("You", style = MaterialTheme.typography.labelMedium, color = palette.textSecondary)
        }
        if (isHost) Text("Host", style = MaterialTheme.typography.labelMedium, color = palette.host)
        Text(status, style = MaterialTheme.typography.labelMedium, color = ring)
    }
}
