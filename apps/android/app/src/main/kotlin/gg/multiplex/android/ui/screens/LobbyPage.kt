package gg.multiplex.android.ui.screens

import android.content.ClipData
import android.content.ClipboardManager
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.Logout
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.Link
import androidx.compose.material.icons.filled.PersonAdd
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.Button
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import coil3.compose.AsyncImage
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.GoingOn
import gg.multiplex.android.Home
import gg.multiplex.android.Remote
import gg.multiplex.android.RoomDeepLink
import gg.multiplex.android.RoomMedia
import gg.multiplex.android.RoomStart
import gg.multiplex.android.Seat
import gg.multiplex.android.TogetherState
import gg.multiplex.android.WatchTogether
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.ServerScope
import gg.multiplex.android.ui.primitives.ButtonLabel
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.primitives.MultiplexBadge
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.together.ParticipantStatus

const val COPY_ROOM_LINK = "Copy Room Link"

/** Goes after the others to the next episode. */
const val FOLLOW = "Follow"

/** The episode that others have gone on to, while this viewer sits in the lobby. It stays offered while it opens, and if that fails. */
internal fun nextOutOfReach(goingOn: GoingOn): MediaItem? = when (goingOn) {
    GoingOn.Staying -> null
    is GoingOn.LeftBehind -> goingOn.next
    is GoingOn.Opening -> goingOn.next
    is GoingOn.Failed -> goingOn.next
}

/** The room before (and between) playback: what it plays, and everyone invited. */
@Composable
internal fun LobbyPage(viewModel: AppViewModel, home: Home) {
    val together by viewModel.together.collectAsStateWithLifecycle()
    val room = together as? TogetherState.InRoom ?: return
    val media by viewModel.roomMedia.collectAsStateWithLifecycle()
    val spacing = Multiplex.spacing
    // The room's video may be on another server than the selected one.
    val shown = media[room.room.id]
    ServerScope(viewModel, shown?.server ?: home.server) {
        Column(
            Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(screenPadding()),
            verticalArrangement = Arrangement.spacedBy(spacing.gutter),
        ) {
            LobbyCard(room, shown, home, viewModel)
        }
    }
}

@Composable
private fun LobbyCard(room: TogetherState.InRoom, media: RoomMedia?, home: Home, viewModel: AppViewModel) {
    val nav = LocalNavigator.current
    val context = LocalContext.current
    val snapshot by room.session.state.collectAsStateWithLifecycle()
    val friends by viewModel.friends.collectAsStateWithLifecycle()
    var inviting by remember(room.room.id) { mutableStateOf(false) }
    val playing = snapshot.link == LinkState.Open && !snapshot.machine.paused
    val roster = Seat.of(room.room, snapshot, home.session.user, (friends as? Remote.Loaded)?.value.orEmpty())
    val start = WatchTogether.start(snapshot.link)
    val goingOn by viewModel.goingOn.collectAsStateWithLifecycle()
    val following = nextOutOfReach(goingOn)
    val hint = following?.let { next -> WatchTogether.goneOnHint(next, snapshot.seats.size > 1) } ?: WatchTogether.lobbyHint(start, roster, playing)
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val type = MaterialTheme.typography
    val expanded = Multiplex.viewport.isExpanded
    val item = media?.item
    val title = item?.let(MediaFacts::title) ?: room.room.title
    val openPlayer = {
        viewModel.reopenRoomVideo()
        nav.playerOpen = true
    }

    Box(Modifier.fillMaxWidth().clip(Multiplex.sheetShape).background(palette.surface1).border(1.dp, palette.surface3, Multiplex.sheetShape)) {
        item?.let(MediaFacts::backdrop)?.let { path ->
            val width = Multiplex.viewport.width
            val url = with(LocalDensity.current) { LocalImages.current.url(path, width.toPx(), width.toPx()) }
            AsyncImage(url, contentDescription = null, contentScale = ContentScale.Crop, alignment = Alignment.TopCenter, modifier = Modifier.matchParentSize())
            Box(Modifier.matchParentSize().background(Brush.verticalGradient(0f to palette.canvas.copy(alpha = 0.1f), 1f to palette.canvas)))
            Box(Modifier.matchParentSize().background(Brush.horizontalGradient(0f to palette.canvas.copy(alpha = 0.9f), 1f to palette.canvas.copy(alpha = 0.2f))))
        }
        val content: @Composable () -> Unit = {
            item?.let { Poster(it, Multiplex.viewport.width * if (expanded) WIDE_POSTER else PHONE_POSTER) }
            Column(verticalArrangement = Arrangement.spacedBy(spacing.half)) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                    Icon(Icons.Default.Groups, null, Modifier.size(LabelGlyph), tint = palette.textSecondary)
                    Text(WATCH_TOGETHER, style = type.titleSmall, color = palette.textSecondary)
                }
                Text(title, style = type.displaySmall, color = palette.textPrimary, maxLines = 3, overflow = TextOverflow.Ellipsis, modifier = Modifier.semantics { heading() })
                item?.let(MediaFacts::secondaryTitle)?.let { Text(it, style = type.bodyLarge, color = palette.textSecondary) }
                if (item != null) {
                    Badges {
                        MultiplexBadge(MediaFacts.typeLabel(item.type))
                        MediaFacts.facts(item).forEach { MultiplexBadge(it, filled = false) }
                    }
                }
                Text(hint, style = type.bodyMedium, color = palette.textSecondary)
                if (item == null) Text("This room's video is not available to you, so playback cannot open here.", style = type.bodyMedium, color = palette.warning)
                // Invite, Leave and Start share one row on a phone.
                val tight = PaddingValues(horizontal = spacing.half + spacing.quarter)
                FlowRow(horizontalArrangement = Arrangement.spacedBy(spacing.half), verticalArrangement = Arrangement.spacedBy(spacing.quarter)) {
                    // Plex lets only the host invite.
                    if (room.hosting) OutlinedButton(onClick = { inviting = true }, contentPadding = tight, modifier = Modifier.semantics { contentDescription = "Invite Friends" }) { ButtonLabel("Invite", Icons.Default.PersonAdd) }
                    OutlinedButton(onClick = viewModel::leaveRoom, contentPadding = tight, modifier = Modifier.semantics { contentDescription = "Leave Room" }) { ButtonLabel("Leave", Icons.AutoMirrored.Filled.Logout) }
                    if (following != null) {
                        val busy = goingOn is GoingOn.Opening
                        Button(onClick = { viewModel.playNext(following) }, enabled = !busy, contentPadding = tight) { ButtonLabel(FOLLOW, Icons.Default.PlayArrow, busy) }
                    }
                    when {
                        start == RoomStart.Reconnect -> Button(onClick = viewModel::reconnectRoom, contentPadding = tight) { ButtonLabel("Reconnect", Icons.Default.Refresh) }
                        item == null -> Unit
                        // Following the others is what most want then.
                        playing && following != null -> OutlinedButton(onClick = openPlayer, contentPadding = tight) { ButtonLabel("Join", Icons.Default.PlayArrow) }
                        playing -> Button(onClick = openPlayer, contentPadding = tight) { ButtonLabel("Join", Icons.Default.PlayArrow) }
                        else -> Button(onClick = { viewModel.startRoom(); if (room.arriving) openPlayer() }, enabled = start == RoomStart.Ready, contentPadding = tight) {
                            ButtonLabel("Start", Icons.Default.PlayArrow, busy = start == RoomStart.Connecting)
                        }
                    }
                    OutlinedButton(onClick = {
                        context.getSystemService(ClipboardManager::class.java)?.setPrimaryClip(ClipData.newPlainText(WATCH_TOGETHER, RoomDeepLink.of(room.room.id)))
                        viewModel.notify("Room link copied.")
                    }) { ButtonLabel(COPY_ROOM_LINK, Icons.Default.Link) }
                }
            }
        }
        if (expanded) {
            Row(Modifier.padding(spacing.gutter), verticalAlignment = Alignment.Bottom, horizontalArrangement = Arrangement.spacedBy(spacing.gutter)) { content() }
        } else {
            Column(Modifier.padding(spacing.gutter), verticalArrangement = Arrangement.spacedBy(spacing.gutter)) { content() }
        }
    }
    Participants(roster)
    if (inviting) InviteSheet(room.room, viewModel, onDismiss = { inviting = false })
}

private const val PHONE_POSTER = 0.29f
private const val WIDE_POSTER = 0.12f
private val LabelGlyph = 18.dp

/** Everyone invited, connected or not. */
@Composable
private fun Participants(roster: List<Seat>) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val columns = if (Multiplex.viewport.isExpanded) 3 else 1
    Column(
        Modifier.fillMaxWidth().border(1.dp, palette.surface3, Multiplex.sheetShape).padding(spacing.gutter),
        verticalArrangement = Arrangement.spacedBy(spacing.half + spacing.quarter),
    ) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text("Participants", style = MaterialTheme.typography.headlineMedium, color = palette.textPrimary, modifier = Modifier.weight(1f).semantics { heading() })
            Text("${roster.size} invited", style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary)
        }
        roster.chunked(columns).forEach { row ->
            Row(horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                row.forEach { ParticipantCard(it, Modifier.weight(1f)) }
                repeat(columns - row.size) { Box(Modifier.weight(1f)) }
            }
        }
    }
}

private val ParticipantPhoto = 44.dp
private val StatusDot = 12.dp

@Composable
private fun ParticipantCard(seat: Seat, modifier: Modifier) {
    val participant = seat.participant
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val dot = when (participant.status) {
        ParticipantStatus.Watching -> palette.syncActive
        ParticipantStatus.InLobby -> palette.accent
        ParticipantStatus.Invited -> palette.textTertiary
    }
    Row(
        modifier.clip(Multiplex.tileShape).background(palette.surface1).border(1.dp, palette.surface3, Multiplex.tileShape).padding(spacing.half).semantics(mergeDescendants = true) {},
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(spacing.half + spacing.quarter),
    ) {
        Box {
            Avatar(participant.name, participant.thumb, ParticipantPhoto)
            Box(Modifier.align(Alignment.BottomEnd).size(StatusDot).border(2.dp, palette.surface1, CircleShape).padding(1.dp).background(dot, CircleShape))
        }
        Column {
            Row {
                Text(participant.name, style = MaterialTheme.typography.bodyLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f, fill = false))
                if (participant.isYou) Text(" (You)", style = MaterialTheme.typography.bodyLarge, color = palette.textSecondary, maxLines = 1)
            }
            Text(seat.status, style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary)
        }
    }
}
