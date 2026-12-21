package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.PersonAdd
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.FilterChip
import androidx.compose.material3.FilterChipDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.style.TextOverflow
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import coil3.compose.AsyncImage
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Remote
import gg.multiplex.android.TogetherState
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.MultiplexRoom
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.account.Friend
import gg.multiplex.core.net.PlexResult
import kotlinx.coroutines.launch

/** Watch Together lobby (rooms on together.plex.tv, friends to invite) and the live SyncPlay room. */
@Composable
fun TogetherScreen(viewModel: AppViewModel, onWatch: () -> Unit) {
    val state by viewModel.together.collectAsStateWithLifecycle()
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val chrome = LocalChromePadding.current
    when (val s = state) {
        is TogetherState.InRoom -> Box(Modifier.fillMaxSize().padding(chrome)) {
            RoomPanel(viewModel, s, onWatch = onWatch)
        }
        is TogetherState.Lobby -> {
            LaunchedEffect(Unit) {
                viewModel.refreshRooms()
                viewModel.loadFriends()
            }
            Column(Modifier.fillMaxSize().padding(chrome).padding(horizontal = spacing.gutter), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text("Watch Together", style = MaterialTheme.typography.titleLarge, color = palette.textPrimary, modifier = Modifier.weight(1f))
                    OutlinedButton(onClick = viewModel::refreshRooms, enabled = !s.loading) { Text(if (s.loading) "Refreshing" else "Refresh") }
                }
                FriendPicker(viewModel)
                if (s.rooms.isEmpty() && !s.loading) {
                    Text("No open rooms. Start one from any movie or episode with Watch Together.", style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary)
                }
                LazyColumn(contentPadding = PaddingValues(bottom = spacing.gutter)) {
                    items(s.rooms, key = { it.id }) { room ->
                        ListItem(
                            onClick = { viewModel.joinRoom(room) },
                            supportingContent = { Text(room.users.joinToString { it.title }.ifEmpty { "Empty room" }) },
                            colors = ListItemDefaults.colors(containerColor = palette.surface1, contentColor = palette.textPrimary, supportingContentColor = palette.textSecondary),
                        ) { Text(room.title) }
                    }
                }
            }
        }
    }
}

/** Friends as selectable chips (names and avatars, never numeric ids); picks are invited to the next room you start. */
@Composable
private fun FriendPicker(viewModel: AppViewModel) {
    val friends by viewModel.friends.collectAsStateWithLifecycle()
    val invitees by viewModel.invitees.collectAsStateWithLifecycle()
    val palette = Multiplex.palette
    Column(verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.quarter)) {
        Text("Invite friends", style = MaterialTheme.typography.titleMedium, color = palette.textPrimary)
        FriendChips(friends, invitees, onToggle = viewModel::toggleInvitee, onRetry = viewModel::retryFriends) { picked ->
            Text(
                if (picked.isEmpty()) "Pick friends, then start Watch Together from any movie or episode." else "The next room you start will invite ${picked.joinToString { it.displayName }}.",
                style = MaterialTheme.typography.bodyMedium,
                color = palette.textSecondary,
                maxLines = 2,
                overflow = TextOverflow.Ellipsis,
            )
        }
    }
}

/** Plex friends as chips, with loading, failure and empty states; [footer] sees the picked friends. */
@Composable
private fun FriendChips(
    friends: Remote<List<Friend>>,
    selected: Set<Long>,
    onToggle: (Friend) -> Unit,
    onRetry: () -> Unit,
    footer: @Composable (picked: List<Friend>) -> Unit,
) {
    val palette = Multiplex.palette
    when (friends) {
        Remote.Idle, Remote.Loading -> Text("Loading your Plex friends…", style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary)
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
            Text("Invite friends", style = MaterialTheme.typography.titleLarge, color = palette.textPrimary)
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
                ) { Text(if (sending) "Sending invites" else "Send invites") }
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
            friend.thumb != null -> {
                { AsyncImage(model = friend.thumb, contentDescription = null, contentScale = ContentScale.Crop, modifier = Modifier.size(FilterChipDefaults.IconSize).clip(CircleShape)) }
            }
            else -> null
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
fun RoomSheet(viewModel: AppViewModel, onDismiss: () -> Unit) {
    val together by viewModel.together.collectAsStateWithLifecycle()
    val room = together as? TogetherState.InRoom ?: return
    MultiplexSheet(onDismiss = onDismiss) {
        RoomPanel(viewModel, room)
    }
}

@Composable
private fun RoomPanel(
    viewModel: AppViewModel,
    room: TogetherState.InRoom,
    onWatch: (() -> Unit)? = null,
) {
    val snapshot by room.session.state.collectAsStateWithLifecycle()
    var inviting by remember(room.room.id) { mutableStateOf(false) }
    MultiplexRoom(
        title = room.room.title,
        snapshot = snapshot,
        hostUsername = room.hostUsername,
        onReady = { report(viewModel, room.session.setReady(it)) },
        onStart = {
            viewModel.startRoom()
            onWatch?.invoke()
        },
        onLeave = viewModel::leaveRoom,
    ) {
        OutlinedButton(onClick = { inviting = true }) {
            Icon(Icons.Default.PersonAdd, null, Modifier.size(ButtonDefaults.IconSize))
            Text("Invite friends", Modifier.padding(start = Multiplex.spacing.quarter))
        }
        if (onWatch != null && room.itemRatingKey != null) {
            FilledTonalButton(onClick = onWatch) { Text("Open player") }
        }
    }
    if (inviting) InviteSheet(viewModel, onDismiss = { inviting = false })
}

private fun report(viewModel: AppViewModel, result: PlexResult<Unit>) {
    if (result is PlexResult.Err) viewModel.notify(result.error.message)
}

private const val NO_FRIENDS = "No Plex friends yet. Add friends at plex.tv to invite them."

