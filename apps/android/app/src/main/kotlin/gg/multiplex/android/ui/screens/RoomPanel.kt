package gg.multiplex.android.ui.screens

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.Logout
import androidx.compose.material.icons.filled.PersonAdd
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.Button
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Phase
import gg.multiplex.android.Remote
import gg.multiplex.android.Seat
import gg.multiplex.android.TogetherState
import gg.multiplex.android.ui.primitives.ButtonLabel
import gg.multiplex.android.ui.theme.Multiplex

/** What the player's room button, and the panel it opens, are called. */
const val ROOM = "Room"
const val INVITE_FRIENDS = "Invite Friends"
const val LEAVE_ROOM = "Leave Room"

internal fun viewers(count: Int): String = if (count == 1) "1 viewer" else "$count viewers"

@Composable
internal fun seatsHere(room: TogetherState.InRoom, viewModel: AppViewModel): List<Seat> {
    val snapshot by room.session.state.collectAsStateWithLifecycle()
    val phase by viewModel.phase.collectAsStateWithLifecycle()
    val friends by viewModel.friends.collectAsStateWithLifecycle()
    val you = (phase as? Phase.Ready)?.home?.session?.user ?: return emptyList()
    return Seat.here(room.room, snapshot, you, (friends as? Remote.Loaded)?.value.orEmpty())
}

private val SeatPhoto = 32.dp
private val ReadyDot = 8.dp

/** Someone watching along: their face, their name, and whether they are waited for. */
@Composable
internal fun SeatRow(seat: Seat, modifier: Modifier = Modifier, photo: Dp = SeatPhoto) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Row(modifier.fillMaxWidth().semantics(mergeDescendants = true) {}, Arrangement.spacedBy(spacing.half), Alignment.CenterVertically) {
        Avatar(seat.participant.name, seat.participant.thumb, photo)
        Text(seat.name, Modifier.weight(1f), style = MaterialTheme.typography.bodyLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
        Box(Modifier.size(ReadyDot).background(if (seat.ready) palette.syncActive else palette.warning, CircleShape))
        Text(if (seat.ready) "Ready" else "Buffering", style = MaterialTheme.typography.bodySmall, color = palette.textSecondary, maxLines = 1)
    }
}

/** The room beside its video: who is here, asking more friends along, which Plex allows only the host, and leaving. */
@Composable
internal fun RoomPanel(seats: List<Seat>, onInvite: (() -> Unit)?, onReconnect: (() -> Unit)?, onLeave: () -> Unit, onDismiss: () -> Unit, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    BackHandler(onBack = onDismiss)
    Column(
        modifier
            .width(PanelWidth)
            .clip(Multiplex.sheetShape)
            .background(palette.surface2)
            // Touches in the gaps between rows belong to the panel, not the video under it.
            .pointerInput(Unit) { awaitPointerEventScope { while (true) awaitPointerEvent() } }
            .verticalScroll(rememberScrollState())
            .padding(spacing.gutter),
        verticalArrangement = Arrangement.spacedBy(spacing.half),
    ) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(ROOM, Modifier.weight(1f).semantics { heading() }, style = MaterialTheme.typography.titleMedium, color = palette.textPrimary)
            if (seats.isNotEmpty()) Text(viewers(seats.size), style = MaterialTheme.typography.bodySmall, color = palette.textSecondary)
        }
        seats.forEach { SeatRow(it) }
        if (onReconnect != null) Button(onReconnect, Modifier.fillMaxWidth()) { ButtonLabel("Reconnect", Icons.Default.Refresh) }
        if (onInvite != null) OutlinedButton(onInvite, Modifier.fillMaxWidth()) { ButtonLabel(INVITE_FRIENDS, Icons.Default.PersonAdd) }
        OutlinedButton(onLeave, Modifier.fillMaxWidth()) { ButtonLabel(LEAVE_ROOM, Icons.AutoMirrored.Filled.Logout) }
    }
}
