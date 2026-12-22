package gg.multiplex.android.ui.screens

import android.os.SystemClock
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.Person
import androidx.compose.material.icons.filled.PersonAdd
import androidx.compose.material3.Button
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.FilterChip
import androidx.compose.material3.FilterChipDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.LoadingIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import coil3.compose.AsyncImage
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Remote
import gg.multiplex.android.RoomMedia
import gg.multiplex.android.RoomRequest
import gg.multiplex.android.SyncStatus
import gg.multiplex.android.TogetherState
import gg.multiplex.android.WatchTogether
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.ui.primitives.ButtonLabel
import gg.multiplex.android.ui.primitives.ImageResolver
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.primitives.MultiplexRoom
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.primitives.MultiplexShelf
import gg.multiplex.android.ui.primitives.MultiplexTile
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.account.Friend
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.together.Room
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.launch

/** Rooms shown on Home's Watch Together shelf: open lobby rooms, or the room this device is in. */
fun homeRooms(together: TogetherState): List<Room> = when (together) {
    is TogetherState.Lobby -> together.rooms
    is TogetherState.InRoom -> listOf(together.room)
}

/** A room card's artwork: the show or movie poster, or its backdrop when the card is [wide]. */
fun roomArtwork(item: MediaItem, wide: Boolean): String? {
    val poster = if (item.type == "episode") item.grandparentThumb ?: item.thumb else item.thumb
    val backdrop = item.art ?: item.grandparentArt
    return if (wide) backdrop ?: poster else poster ?: backdrop
}

/** Participant summary for a Watch Together room tile. */
fun roomParticipants(users: List<String>): String {
    val names = users.map { it.trim() }.filter { it.isNotEmpty() }
    return when (names.size) {
        0 -> "Watch Together"
        1 -> names[0]
        2 -> "${names[0]} and ${names[1]}"
        else -> "${names[0]} and ${names.size - 1} others"
    }
}

/**
 * Watch Together at the top of Home, only while a room is open or joined. Tapping a room joins it,
 * with progress on its card until its video opens; tapping the room this device is in reopens its
 * sheet.
 */
@Composable
fun WatchTogetherShelf(
    rooms: List<Room>,
    active: TogetherState.InRoom?,
    media: Map<String, RoomMedia>,
    request: RoomRequest?,
    onJoin: (Room) -> Unit,
    onOpenActiveRoom: () -> Unit,
    modifier: Modifier = Modifier,
) {
    MultiplexShelf("Watch Together", rooms, key = { it.id }, modifier = modifier) { room ->
        val joined = active?.takeIf { it.room.id == room.id }
        val invited = room.users.map { it.title }
        // In a room, whoever is connected right now; before that, everyone Plex lists for it.
        val people = if (joined == null) invited else {
            val snapshot by joined.session.state.collectAsStateWithLifecycle()
            snapshot.seats.keys.toList().ifEmpty { invited }
        }
        RoomCard(
            room = room,
            media = media[room.id],
            people = people,
            joined = joined != null,
            opening = request == RoomRequest.Joining(room.id),
            onClick = { if (joined != null) onOpenActiveRoom() else onJoin(room) },
        )
    }
}

@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
private fun RoomCard(room: Room, media: RoomMedia?, people: List<String>, joined: Boolean, opening: Boolean, onClick: () -> Unit) {
    val wide = Multiplex.viewport.isExpanded
    val aspect = if (wide) MultiplexTokens.Primitive.TileStill else MultiplexTokens.Primitive.TilePoster
    val title = room.title.ifBlank { "Watch Together" }
    // The room's server may not be the selected one, so its artwork cannot use Home's resolver.
    val images = remember(media?.server) {
        ImageResolver { path, width, height -> media?.let { LibraryClient.imageUrl(it.server, path, width, height) } }
    }
    val artwork = media?.let { roomArtwork(it.item, wide) }
    CompositionLocalProvider(LocalImages provides images) {
        MultiplexTile(
            title = title,
            imagePath = artwork,
            aspect = aspect,
            width = if (wide) posterWidth() * 2 else posterWidth(aspect),
            onClick = onClick,
            onClickLabel = if (joined) "Open room" else "Join room",
            subtitle = roomParticipants(people),
            badge = { RoomBadge(joined) },
            overlay = {
                val palette = Multiplex.palette
                AvatarStack(people, Modifier.align(Alignment.BottomStart))
                val fade = tween<Float>(MultiplexTokens.Motion.LiftMs, easing = MultiplexTokens.Motion.Easing)
                AnimatedVisibility(opening, Modifier.matchParentSize(), enter = fadeIn(fade), exit = fadeOut(fade)) {
                    Box(Modifier.background(palette.canvas.copy(alpha = OPENING_SCRIM_ALPHA)), contentAlignment = Alignment.Center) {
                        LoadingIndicator(Modifier.semantics { contentDescription = "Joining $title" }, color = palette.textPrimary)
                    }
                }
            },
        )
    }
}

private const val OPENING_SCRIM_ALPHA = 0.6f

/** Up to three overlapping initials over a vignette. The names are in the caption, so TalkBack skips these. */
@Composable
private fun AvatarStack(people: List<String>, modifier: Modifier = Modifier) {
    val initials = people.mapNotNull { it.trim().firstOrNull()?.uppercaseChar() }.take(MAX_AVATARS)
    if (initials.isEmpty()) return
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Row(
        modifier
            .fillMaxWidth()
            .background(Brush.verticalGradient(listOf(palette.canvas.copy(alpha = 0f), palette.canvas.copy(alpha = AVATAR_SCRIM_ALPHA))))
            .padding(start = spacing.half, end = spacing.half, top = spacing.gutter, bottom = spacing.half)
            .clearAndSetSemantics {},
        horizontalArrangement = Arrangement.spacedBy(-AvatarOverlap),
    ) {
        initials.forEach { initial ->
            Box(
                Modifier.size(AvatarSize).background(palette.surface4, CircleShape).border(AvatarRing, palette.canvas, CircleShape),
                contentAlignment = Alignment.Center,
            ) { Text(initial.toString(), style = MaterialTheme.typography.labelSmall, color = palette.textPrimary) }
        }
    }
}

private const val MAX_AVATARS = 3
private const val AVATAR_SCRIM_ALPHA = 0.8f
private val AvatarSize = 24.dp
private val AvatarOverlap = 6.dp
private val AvatarRing = 1.5.dp

/** `Together`, or `In room` in the sync color for the room this device is in. Sized to fit a three-across poster. */
@Composable
private fun RoomBadge(joined: Boolean) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val content = if (joined) palette.onState else palette.textPrimary
    Row(
        Modifier
            .padding(spacing.half)
            .background(if (joined) palette.syncActive else palette.canvas.copy(alpha = ROOM_BADGE_ALPHA), CircleShape)
            .padding(horizontal = spacing.half, vertical = spacing.quarter / 2),
        horizontalArrangement = Arrangement.spacedBy(spacing.quarter),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Icon(Icons.Default.Groups, contentDescription = null, tint = content, modifier = Modifier.size(BadgeIconSize))
        Text(if (joined) "In room" else "Together", style = MaterialTheme.typography.labelSmall, color = content, maxLines = 1, softWrap = false)
    }
}

private val BadgeIconSize = 14.dp
private const val ROOM_BADGE_ALPHA = 0.72f

/** Plex friends as chips, with loading, failure and empty states; [footer] sees the picked friends. */
@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
private fun FriendChips(
    friends: Remote<List<Friend>>,
    selected: Set<Long>,
    onToggle: (Friend) -> Unit,
    onRetry: () -> Unit,
    footer: @Composable (picked: List<Friend>) -> Unit = {},
) {
    val palette = Multiplex.palette
    when (friends) {
        Remote.Idle, Remote.Loading -> Box(
            Modifier.fillMaxWidth().padding(vertical = Multiplex.spacing.half).semantics { contentDescription = "Loading Plex friends" },
            contentAlignment = Alignment.CenterStart,
        ) { LoadingIndicator() }
        is Remote.Failed -> Row(verticalAlignment = Alignment.CenterVertically) {
            Text(friends.error.message, style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary, modifier = Modifier.weight(1f))
            TextButton(onClick = onRetry) { Text("Retry") }
        }
        is Remote.Loaded -> if (friends.value.isEmpty()) {
            Text(NO_FRIENDS, style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary)
        } else {
            LazyRow(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.half)) {
                items(friends.value, key = { it.id }) { friend -> FriendChip(friend, friend.id in selected) { onToggle(friend) } }
            }
            footer(friends.value.filter { it.id in selected })
        }
    }
}

/**
 * The in-room invite picker: picks are sent to this room with `POST /rooms/{id}/invite`, and the
 * sheet closes once Plex accepts them.
 */
@Composable
private fun InviteSheet(viewModel: AppViewModel, onDismiss: () -> Unit) {
    val friends by viewModel.friends.collectAsStateWithLifecycle()
    var picked by remember { mutableStateOf(emptySet<Long>()) }
    var sending by remember { mutableStateOf(false) }
    val scope = rememberCoroutineScope()
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    LaunchedEffect(Unit) { viewModel.loadFriends() }
    MultiplexSheet(onDismiss = onDismiss) {
        Column(Modifier.padding(horizontal = spacing.gutter, vertical = spacing.half), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
            Text("Invite Friends", style = MaterialTheme.typography.titleLarge, color = palette.textPrimary)
            FriendChips(friends, picked, onToggle = { friend -> picked = if (friend.id in picked) picked - friend.id else picked + friend.id }, onRetry = viewModel::retryFriends) { chosen ->
                FilledTonalButton(
                    enabled = chosen.isNotEmpty() && !sending,
                    onClick = {
                        sending = true
                        scope.launch {
                            val sent = viewModel.inviteToRoom(picked)
                            sending = false
                            if (sent) onDismiss()
                        }
                    },
                ) { ButtonLabel("Send invites", Icons.Default.PersonAdd, busy = sending) }
            }
        }
    }
}

/**
 * Watch Together's first step, as on Web and iOS: pick who to invite, or nobody, then the room is
 * made and its lobby opens. The sheet and its picks stay while the room is made, so a refusal can
 * be retried.
 */
@Composable
fun StartRoomSheet(item: MediaItem, viewModel: AppViewModel) {
    val friends by viewModel.friends.collectAsStateWithLifecycle()
    val request by viewModel.roomRequest.collectAsStateWithLifecycle()
    var picked by remember(item.ratingKey) { mutableStateOf(emptySet<Long>()) }
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    MultiplexSheet(onDismiss = viewModel::closeFriendPicker) {
        Column(
            Modifier.padding(start = spacing.gutter, end = spacing.gutter, bottom = spacing.gutter),
            verticalArrangement = Arrangement.spacedBy(spacing.half),
        ) {
            Text("Watch Together", style = MaterialTheme.typography.titleLarge, color = palette.textPrimary)
            Text(
                "Invite friends to watch ${item.title} with you.",
                style = MaterialTheme.typography.bodyMedium,
                color = palette.textSecondary,
                maxLines = 2,
                overflow = TextOverflow.Ellipsis,
            )
            FriendChips(friends, picked, onToggle = { friend -> picked = if (friend.id in picked) picked - friend.id else picked + friend.id }, onRetry = viewModel::retryFriends)
            Button(onClick = { viewModel.startWatchTogether(item, picked) }, enabled = request == null, modifier = Modifier.fillMaxWidth()) {
                ButtonLabel(WatchTogether.startRoomLabel(picked.size), Icons.Default.Groups, busy = request == RoomRequest.Starting(item.ratingKey))
            }
        }
    }
}

@Composable
private fun FriendChip(friend: Friend, selected: Boolean, onToggle: () -> Unit) {
    val palette = Multiplex.palette
    FilterChip(
        selected = selected,
        onClick = onToggle,
        label = { Text(friend.displayName, maxLines = 1, overflow = TextOverflow.Ellipsis) },
        leadingIcon = when {
            selected -> {
                { Icon(Icons.Default.Check, "Invited", Modifier.size(FilterChipDefaults.IconSize)) }
            }
            // The person glyph stays when there is no photo or it fails, so a chip never has a blank gap.
            else -> {
                {
                    Box(Modifier.size(FilterChipDefaults.IconSize).clip(CircleShape)) {
                        Icon(Icons.Default.Person, null, Modifier.matchParentSize(), tint = palette.textTertiary)
                        if (friend.thumb != null) AsyncImage(model = friend.thumb, contentDescription = null, contentScale = ContentScale.Crop, modifier = Modifier.matchParentSize())
                    }
                }
            }
        },
        colors = FilterChipDefaults.filterChipColors(
            containerColor = palette.surface2,
            labelColor = palette.textSecondary,
            selectedContainerColor = palette.accent,
            selectedLabelColor = palette.onAccent,
            selectedLeadingIconColor = palette.onAccent,
        ),
    )
}

@Composable
fun RoomSheet(viewModel: AppViewModel, onDismiss: () -> Unit, onWatch: (() -> Unit)? = null) {
    val together by viewModel.together.collectAsStateWithLifecycle()
    val room = together as? TogetherState.InRoom ?: return
    MultiplexSheet(onDismiss = onDismiss) {
        RoomPanel(viewModel, room, onWatch = onWatch)
    }
}

/** How this device is doing against [room], measured from its session and the player. */
@Composable
internal fun roomSyncStatus(viewModel: AppViewModel, room: TogetherState.InRoom): SyncStatus {
    val measure = remember(room) {
        { snapshot: RoomSnapshot, playback: PlaybackStatus ->
            WatchTogether.syncStatus(snapshot, playback, room.itemRatingKey, System.currentTimeMillis(), SystemClock.elapsedRealtime())
        }
    }
    val status = viewModel.engine.status
    val sync by remember(room) { combine(room.session.state, status, measure) }
        .collectAsStateWithLifecycle(remember(room) { measure(room.session.state.value, status.value) })
    return sync
}

@Composable
private fun RoomPanel(viewModel: AppViewModel, room: TogetherState.InRoom, onWatch: (() -> Unit)?) {
    val snapshot by room.session.state.collectAsStateWithLifecycle()
    var inviting by remember(room.room.id) { mutableStateOf(false) }
    MultiplexRoom(
        title = room.room.title,
        snapshot = snapshot,
        sync = roomSyncStatus(viewModel, room),
        hostUsername = room.hostUsername,
        onStart = {
            viewModel.startRoom()
            onWatch?.invoke()
        },
        onWatch = onWatch.takeIf { room.itemRatingKey != null },
        onInvite = { inviting = true },
        onLeave = viewModel::leaveRoom,
    )
    if (inviting) InviteSheet(viewModel, onDismiss = { inviting = false })
}

private const val NO_FRIENDS = "No Plex friends yet. Add friends at plex.tv to invite them."
