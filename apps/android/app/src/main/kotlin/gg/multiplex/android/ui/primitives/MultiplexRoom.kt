package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.style.TextOverflow
import gg.multiplex.android.RoomStart
import gg.multiplex.android.WatchTogether
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.syncplay.Seat
import gg.multiplex.tokens.MultiplexTokens

/**
 * Shared room controls for the Rooms tab and the player sheet: seats, ready toggle, and the host's
 * Start, which unlocks once everyone present is ready (as on Web and Desktop).
 */
@Composable
fun MultiplexRoom(
    title: String,
    snapshot: RoomSnapshot,
    hostUsername: String?,
    onReady: (Boolean) -> Unit,
    onStart: () -> Unit,
    onLeave: () -> Unit,
    actions: @Composable () -> Unit,
) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val localUsername = snapshot.machine.localDeviceId
    val ready = snapshot.seats[localUsername]?.isReady == true
    val start = WatchTogether.start(snapshot, hostUsername)
    Column(
        Modifier.fillMaxWidth().verticalScroll(rememberScrollState()).padding(spacing.gutter),
        verticalArrangement = Arrangement.spacedBy(spacing.half),
    ) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f)) {
                Text(title, style = MaterialTheme.typography.titleLarge, color = palette.textPrimary)
                val color = when (snapshot.link) {
                    LinkState.Open -> palette.syncActive
                    LinkState.Connecting -> palette.warning
                    LinkState.Idle, LinkState.Closed -> palette.offline
                }
                Text(WatchTogether.linkLabel(snapshot.link), style = MaterialTheme.typography.labelMedium, color = color)
            }
            TextButton(onClick = onLeave) { Text("Leave room") }
        }
        FlowRow(horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
            FilledTonalButton(onClick = { onReady(!ready) }, enabled = snapshot.link == LinkState.Open) {
                Text(if (ready) "Not ready" else "I'm ready")
            }
            if (start != RoomStart.WaitingForHost) {
                Button(onClick = onStart, enabled = start == RoomStart.Ready) { Text("Start") }
            }
            actions()
        }
        Text(WatchTogether.startHint(start), style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary)
        snapshot.seats.values.forEach { seat ->
            SeatView(seat, isLocal = seat.username == localUsername, isHost = seat.username == hostUsername)
        }
    }
}

@Composable
private fun SeatView(seat: Seat, isLocal: Boolean, isHost: Boolean) {
    val palette = Multiplex.palette
    val avatar = Multiplex.viewport.vh(MultiplexTokens.Primitive.RoomAvatarVh)
    val (status, ring) = when (seat.isReady) {
        true -> "Ready" to palette.syncActive
        false -> "Not ready" to palette.warning
        null -> "Waiting" to palette.offline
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
