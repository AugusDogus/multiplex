package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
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
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.style.TextOverflow
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import coil3.compose.AsyncImage
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.Remote
import gg.multiplex.android.TogetherState
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.MultiplexRoom
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.primitives.RoomChat
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.account.Friend
import gg.multiplex.core.net.PlexResult

/** Watch Together lobby (rooms on together.plex.tv, friends to invite) and the live room with seats, chat and reactions. */
@Composable
fun TogetherScreen(viewModel: AppViewModel, home: Home, onWatch: () -> Unit) {
    val state by viewModel.together.collectAsStateWithLifecycle()
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val chrome = LocalChromePadding.current
    when (val s = state) {
        is TogetherState.InRoom -> {
            val snapshot by s.session.state.collectAsStateWithLifecycle()
            Column(Modifier.fillMaxSize().padding(chrome)) {
                FilledTonalButton(onClick = onWatch, modifier = Modifier.padding(horizontal = spacing.gutter)) { Text("Start watching") }
                MultiplexRoom(
                    title = s.room.title,
                    snapshot = snapshot,
                    localUsername = home.session.user.username,
                    onReady = { report(viewModel, s.session.setReady(it)) },
                    onSend = { report(viewModel, s.session.sendChat(it)) },
                    onReact = { report(viewModel, s.session.react(it.wire)) },
                    onLeave = viewModel::leaveRoom,
                    modifier = Modifier.weight(1f).fillMaxSize(),
                )
            }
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
    val spacing = Multiplex.spacing
    Column(verticalArrangement = Arrangement.spacedBy(spacing.quarter)) {
        Text("Invite friends", style = MaterialTheme.typography.titleMedium, color = palette.textPrimary)
        when (val f = friends) {
            Remote.Idle, Remote.Loading -> Text("Loading your Plex friends…", style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary)
            is Remote.Failed -> Row(verticalAlignment = Alignment.CenterVertically) {
                Text(f.error.message, style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary, modifier = Modifier.weight(1f))
                TextButton(onClick = viewModel::retryFriends) { Text("Retry") }
            }
            is Remote.Loaded -> if (f.value.isEmpty()) {
                Text("No Plex friends yet. Add friends at plex.tv to invite them.", style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary)
            } else {
                LazyRow(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                    items(f.value, key = { it.id }) { friend -> FriendChip(friend, friend.id in invitees) { viewModel.toggleInvitee(friend) } }
                }
                val picked = f.value.filter { it.id in invitees }
                Text(
                    if (picked.isEmpty()) "Pick friends, then start Watch Together from any movie or episode." else "Rooms you start will invite ${picked.joinToString { it.displayName }}.",
                    style = MaterialTheme.typography.bodyMedium,
                    color = palette.textSecondary,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                )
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
fun RoomChatSheet(viewModel: AppViewModel, onDismiss: () -> Unit) {
    val together by viewModel.together.collectAsStateWithLifecycle()
    val room = together as? TogetherState.InRoom ?: return
    val snapshot by room.session.state.collectAsStateWithLifecycle()
    MultiplexSheet(onDismiss = onDismiss) {
        Column(Modifier.padding(Multiplex.spacing.half)) {
            Text(room.room.title, style = MaterialTheme.typography.titleMedium, maxLines = 1)
            RoomChat(
                snapshot,
                onSend = { report(viewModel, room.session.sendChat(it)) },
                onReact = { report(viewModel, room.session.react(it.wire)) },
            )
        }
    }
}

private fun report(viewModel: AppViewModel, result: PlexResult<Unit>) {
    if (result is PlexResult.Err) viewModel.notify(result.error.message)
}
