package gg.multiplex.android.ui.screens

import android.os.SystemClock
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.Button
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.Icon
import androidx.compose.material3.LoadingIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.FriendPick
import gg.multiplex.android.Remote
import gg.multiplex.android.RoomMedia
import gg.multiplex.android.RoomRequest
import gg.multiplex.android.SyncStatus
import gg.multiplex.android.TogetherState
import gg.multiplex.android.WatchTogether
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.ButtonLabel
import gg.multiplex.android.ui.primitives.ImageResolver
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.primitives.MultiplexShelf
import gg.multiplex.android.ui.primitives.MultiplexTile
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.account.Friend
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.together.LobbyRoster
import gg.multiplex.core.together.Participant
import gg.multiplex.core.together.Room
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.launch

const val WATCH_TOGETHER = "Watch Together"

/** Rooms shown on Home's Watch Together shelf: open lobby rooms, or the room this device is in. */
fun homeRooms(together: TogetherState): List<Room> = when (together) {
    is TogetherState.Lobby -> together.rooms
    is TogetherState.InRoom -> listOf(together.room)
}

/** Everyone [room] was made for, you first, with the photo Plex has of them. */
internal fun roomPeople(room: Room, you: PlexUser, friends: Remote<List<Friend>>): List<Participant> =
    LobbyRoster.of(room.users, seats = emptyList(), playing = false, you, (friends as? Remote.Loaded)?.value.orEmpty())

/** Participant summary for a Watch Together room tile. */
fun roomParticipants(users: List<String>): String {
    val names = users.map { it.trim() }.filter { it.isNotEmpty() }
    return when (names.size) {
        0 -> WATCH_TOGETHER
        1 -> names[0]
        2 -> "${names[0]} and ${names[1]}"
        else -> "${names[0]} and ${names.size - 1} others"
    }
}

/**
 * Watch Together at the top of Home, only while a room is open or joined. Tapping a room joins it,
 * with progress on its card until its lobby opens; tapping the room this device is in goes back to
 * its lobby.
 */
@Composable
internal fun WatchTogetherShelf(
    rooms: List<Room>,
    active: TogetherState.InRoom?,
    media: Map<String, RoomMedia>,
    request: RoomRequest?,
    you: PlexUser,
    friends: Remote<List<Friend>>,
    onJoin: (Room) -> Unit,
    onRemove: (Room) -> Unit,
    onOpenActiveRoom: () -> Unit,
    modifier: Modifier = Modifier,
) {
    MultiplexShelf(WATCH_TOGETHER, rooms, key = { it.id }, modifier = modifier) { room ->
        val joined = active?.room?.id == room.id
        RoomCard(
            room = room,
            media = media[room.id],
            people = roomPeople(room, you, friends),
            joined = joined,
            opening = request == RoomRequest.Joining(room.id),
            onClick = { if (joined) onOpenActiveRoom() else onJoin(room) },
            onRemove = if (joined) null else ({ onRemove(room) }),
        )
    }
}

@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
private fun RoomCard(room: Room, media: RoomMedia?, people: List<Participant>, joined: Boolean, opening: Boolean, onClick: () -> Unit, onRemove: (() -> Unit)?) {
    val aspect = MultiplexTokens.Primitive.TilePoster
    val title = media?.let { MediaFacts.title(it.item) } ?: room.title.ifBlank { WATCH_TOGETHER }
    var menu by remember(room.id) { mutableStateOf(false) }
    // The room's server may not be the selected one, so its artwork cannot use Home's resolver.
    val images = remember(media?.server) {
        ImageResolver { path, width, height -> media?.let { LibraryClient.imageUrl(it.server, path, width, height) } }
    }
    CompositionLocalProvider(LocalImages provides images) {
        Box {
            MultiplexTile(
                title = title,
                imagePath = media?.let { MediaFacts.poster(it.item) ?: it.item.art },
                aspect = aspect,
                width = posterWidth(aspect),
                onClick = onClick,
                onClickLabel = if (joined) "Open room" else "Join room",
                lines = listOf(roomParticipants(people.map { it.name })),
                badge = { RoomBadge(joined) },
                menu = if (onRemove == null) null else ({ CardMenuButton(title) { menu = true } }),
                overlay = {
                    val palette = Multiplex.palette
                    AvatarStack(people, Modifier.align(Alignment.BottomStart))
                    AnimatedVisibility(opening, Modifier.matchParentSize(), enter = fadeIn(Multiplex.fadeSpec()), exit = fadeOut(Multiplex.fadeSpec())) {
                        Box(Modifier.background(palette.canvas.copy(alpha = OPENING_SCRIM_ALPHA)), contentAlignment = Alignment.Center) {
                            LoadingIndicator(Modifier.semantics { contentDescription = "Joining $title" }, color = palette.textPrimary)
                        }
                    }
                },
            )
            if (onRemove != null) {
                Box(Modifier.align(Alignment.TopEnd).size(MenuTarget)) {
                    DropdownMenu(menu, onDismissRequest = { menu = false }, shape = Multiplex.sheetShape) {
                        DropdownMenuItem(text = { Text("Join") }, leadingIcon = { Icon(Icons.Default.PlayArrow, null) }, onClick = { menu = false; onClick() })
                        DropdownMenuItem(text = { Text("Remove") }, leadingIcon = { Icon(Icons.Default.Delete, null) }, onClick = { menu = false; onRemove() })
                    }
                }
            }
        }
    }
}

private const val OPENING_SCRIM_ALPHA = 0.6f

/** Up to [MAX_AVATARS] overlapping faces over a vignette. The names are in the caption, so TalkBack skips these. */
@Composable
private fun AvatarStack(people: List<Participant>, modifier: Modifier = Modifier) {
    if (people.isEmpty()) return
    val palette = Multiplex.darkPalette
    val spacing = Multiplex.spacing
    Row(
        modifier
            .fillMaxWidth()
            .background(Brush.verticalGradient(listOf(palette.canvas.copy(alpha = 0f), palette.canvas.copy(alpha = AVATAR_SCRIM_ALPHA))))
            .padding(start = spacing.half, end = spacing.half, top = spacing.gutter, bottom = spacing.half)
            .clearAndSetSemantics {},
        horizontalArrangement = Arrangement.spacedBy(-AvatarOverlap),
    ) {
        people.take(MAX_AVATARS).forEach { Avatar(it.name, it.thumb, AvatarSize, Modifier.border(AvatarRing, palette.canvas, CircleShape)) }
    }
}

private const val MAX_AVATARS = 4
private const val AVATAR_SCRIM_ALPHA = 0.8f
private val AvatarSize = 28.dp
private val AvatarOverlap = 8.dp
private val AvatarRing = 1.5.dp

/** `In room` in the sync color for the room this device is in. The others have only the glyph, beside their menu. */
@Composable
private fun RoomBadge(joined: Boolean) {
    val palette = Multiplex.palette
    val dark = Multiplex.darkPalette
    val spacing = Multiplex.spacing
    val content = if (joined) palette.onState else dark.textPrimary
    Row(
        Modifier
            .padding(spacing.half)
            .background(if (joined) palette.syncActive else dark.canvas.copy(alpha = ROOM_BADGE_ALPHA), CircleShape)
            .padding(horizontal = spacing.half, vertical = spacing.quarter / 2),
        horizontalArrangement = Arrangement.spacedBy(spacing.quarter),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Icon(Icons.Default.Groups, contentDescription = null, tint = content, modifier = Modifier.size(BadgeIconSize))
        if (joined) Text("In room", style = MaterialTheme.typography.labelSmall, color = content, maxLines = 1, softWrap = false)
    }
}

private val BadgeIconSize = 14.dp
private const val ROOM_BADGE_ALPHA = 0.6f

/** Who can be invited, minus everyone already in the room. */
fun invitable(friends: List<Friend>, already: Set<Long>): List<Friend> = friends.filterNot { it.id in already }

/** `Create room`, or `Invite 2` once someone is picked, as on Web. */
fun createRoomLabel(picked: Int): String = if (picked == 0) "Create room" else "Invite $picked"

/**
 * Picks friends as rows: photo, name, username and a check. It keeps its picks while [busy], so a
 * refusal can be tried again. [confirm] is the action for the picks so far.
 */
@Composable
private fun FriendPicker(
    title: String,
    subtitle: String,
    empty: String,
    already: Set<Long>,
    viewModel: AppViewModel,
    busy: Boolean,
    onDismiss: () -> Unit,
    confirm: @Composable (picked: Set<Long>) -> Unit,
) {
    val friends by viewModel.friends.collectAsStateWithLifecycle()
    var picked by remember { mutableStateOf(emptySet<Long>()) }
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    LaunchedEffect(Unit) { viewModel.loadFriends() }
    MultiplexSheet(onDismiss = onDismiss) {
        SheetTitle(title, subtitle, Modifier.padding(bottom = spacing.half))
        Row(
            Modifier.fillMaxWidth().padding(horizontal = spacing.gutter).clip(Multiplex.tileShape).background(palette.surface3).heightIn(min = SheetRowHeight).padding(start = spacing.half + spacing.quarter),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(
                when (picked.size) {
                    0 -> "Select friends below to invite them."
                    1 -> "1 friend selected"
                    else -> "${picked.size} friends selected"
                },
                style = MaterialTheme.typography.bodyMedium,
                color = if (picked.isEmpty()) palette.textSecondary else palette.textPrimary,
                modifier = Modifier.weight(1f),
            )
            if (picked.isNotEmpty()) TextButton(onClick = { picked = emptySet() }, enabled = !busy) { Text("Clear") }
        }
        Column(Modifier.weight(1f, fill = false).verticalScroll(rememberScrollState()).padding(vertical = spacing.half)) {
            Text("Friends and Accounts with Library Access", style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary, modifier = Modifier.padding(horizontal = spacing.gutter, vertical = spacing.quarter))
            when (val f = friends) {
                Remote.Idle, Remote.Loading -> Box(Modifier.fillMaxWidth().padding(spacing.gutter), contentAlignment = Alignment.Center) {
                    BusySpinner(Modifier.size(CheckSize).semantics { contentDescription = "Loading Plex friends" })
                }
                is Remote.Failed -> Gutters { InlineMessage(f.error, onRetry = viewModel::retryFriends) }
                is Remote.Loaded -> {
                    val list = invitable(f.value, already)
                    if (list.isEmpty()) Gutters { InlineMessage(empty) }
                    list.forEach { friend -> FriendRow(friend, friend.id in picked, !busy) { on -> picked = if (on) picked + friend.id else picked - friend.id } }
                }
            }
        }
        Row(Modifier.fillMaxWidth().padding(start = spacing.gutter, end = spacing.gutter, bottom = spacing.half), horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
            OutlinedButton(onClick = onDismiss, enabled = !busy, modifier = Modifier.weight(1f)) { Text("Cancel") }
            Box(Modifier.weight(1f)) { confirm(picked) }
        }
    }
}

private val CheckSize = 22.dp
private val FriendPhoto = 36.dp

@Composable
private fun FriendRow(friend: Friend, picked: Boolean, enabled: Boolean, onPick: (Boolean) -> Unit) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Row(
        Modifier.fillMaxWidth().toggleable(picked, enabled = enabled, role = Role.Checkbox, onValueChange = onPick).padding(horizontal = spacing.gutter, vertical = spacing.half),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(spacing.half + spacing.quarter),
    ) {
        Avatar(friend.displayName, friend.thumb, FriendPhoto)
        Column(Modifier.weight(1f)) {
            Text(friend.displayName, style = MaterialTheme.typography.labelLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            friend.username?.takeIf { it.isNotBlank() && it != friend.displayName }?.let { Text(it, style = MaterialTheme.typography.bodySmall, color = palette.textSecondary, maxLines = 1) }
        }
        val disc = if (picked) Modifier.background(palette.accent, CircleShape) else Modifier.border(1.dp, palette.textTertiary, CircleShape)
        Box(Modifier.size(CheckSize).then(disc), contentAlignment = Alignment.Center) {
            if (picked) Icon(Icons.Default.Check, null, Modifier.size(BadgeIconSize), tint = palette.onAccent)
        }
    }
}

/** Watch Together's first step: pick who to invite, or nobody. Then the room is made, and its lobby opens unless the video plays here already. */
@Composable
internal fun StartRoomSheet(pick: FriendPick, viewModel: AppViewModel) {
    val media = pick.media
    val request by viewModel.roomRequest.collectAsStateWithLifecycle()
    val busy = request != null
    FriendPicker(
        WATCH_TOGETHER,
        "Choose who can join the synchronized session for ${MediaFacts.title(media.item)}.",
        "No Plex friends yet. Add friends at plex.tv to invite them, or create a room for yourself.",
        already = emptySet(),
        viewModel,
        busy,
        onDismiss = viewModel::closeFriendPicker,
    ) { picked ->
        Button(onClick = { viewModel.startWatchTogether(pick, picked) }, enabled = !busy, modifier = Modifier.fillMaxWidth()) {
            ButtonLabel(createRoomLabel(picked.size), Icons.Default.Groups, busy = request == RoomRequest.Starting(media.item.ratingKey))
        }
    }
}

/** Invites more friends to the room you are in (`POST /rooms/{id}/invite`); it closes once Plex accepts them. */
@Composable
internal fun InviteSheet(room: Room, viewModel: AppViewModel, onDismiss: () -> Unit) {
    var sending by remember { mutableStateOf(false) }
    val scope = rememberCoroutineScope()
    FriendPicker(
        "Invite Friends",
        "Add more people to this Watch Together session.",
        "Everyone you can invite is already in this session.",
        already = room.users.map { it.id }.toSet(),
        viewModel,
        sending,
        onDismiss,
    ) { picked ->
        Button(
            onClick = {
                sending = true
                scope.launch {
                    val sent = viewModel.inviteToRoom(picked)
                    sending = false
                    if (sent) onDismiss()
                }
            },
            enabled = picked.isNotEmpty() && !sending,
            modifier = Modifier.fillMaxWidth(),
        ) { ButtonLabel(if (picked.isEmpty()) "Invite" else "Invite ${picked.size}", Icons.Default.Groups, busy = sending) }
    }
}

/** How this device is doing against [room], measured from its session and the player. */
@Composable
internal fun roomSyncStatus(viewModel: AppViewModel, room: TogetherState.InRoom): SyncStatus = key(room) {
    // Keyed, or the room of the next episode begins with the last word of the one before.
    val measure = remember(room) {
        { snapshot: RoomSnapshot, playback: PlaybackStatus ->
            val sync = WatchTogether.syncStatus(snapshot, playback, room.itemRatingKey, System.currentTimeMillis(), SystemClock.elapsedRealtime())
            if (sync == SyncStatus.Paused && room.arriving && !room.session.hasAuthoritativeState) SyncStatus.Gathering else sync
        }
    }
    val status = viewModel.engine.status
    val sync by remember(room) { combine(room.session.state, status, measure) }
        .collectAsStateWithLifecycle(remember(room) { measure(room.session.state.value, status.value) })
    sync
}
