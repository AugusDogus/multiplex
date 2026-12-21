package gg.multiplex.android.ui.screens

import android.content.ClipData
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.interaction.MutableInteractionSource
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
import androidx.compose.material.icons.filled.ContentCopy
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.FilterChip
import androidx.compose.material3.FilterChipDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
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
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.ClipEntry
import androidx.compose.ui.platform.LocalClipboard
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.text.style.TextOverflow
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import coil3.compose.AsyncImage
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.Remote
import gg.multiplex.android.RoomDeepLink
import gg.multiplex.android.TogetherState
import gg.multiplex.android.ui.primitives.CopyFeedback
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.MultiplexRoom
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.primitives.RoomChat
import gg.multiplex.android.ui.primitives.pressScale
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.account.Friend
import gg.multiplex.core.net.PlexResult
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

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
            val invite = remember(s.room.id) { RoomDeepLink.invite(s.room.id) }
            val snackbar = remember { SnackbarHostState() }
            val scope = rememberCoroutineScope()
            Box(Modifier.fillMaxSize().padding(chrome)) {
                Column(Modifier.fillMaxSize()) {
                    Row(
                        Modifier.padding(horizontal = spacing.gutter),
                        horizontalArrangement = Arrangement.spacedBy(spacing.half),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        FilledTonalButton(onClick = onWatch) { Text("Start watching") }
                        invite?.let { link ->
                            CopyInviteButton(link, onCopied = {
                                scope.launch {
                                    // A repeat copy replaces the toast instead of queueing another.
                                    snackbar.currentSnackbarData?.dismiss()
                                    snackbar.showSnackbar("Invite link copied")
                                }
                            })
                        }
                    }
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
                SnackbarHost(snackbar, Modifier.align(Alignment.BottomCenter))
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

/**
 * Copies the room's invite link. The button confirms inline ("Copied" with a check) for
 * [CopyFeedback.HOLD_MS]; both labels share one slot so the button never changes width, and the
 * swap is an opacity crossfade, which reduced motion keeps.
 */
@Composable
private fun CopyInviteButton(link: String, onCopied: () -> Unit) {
    val clipboard = LocalClipboard.current
    val scope = rememberCoroutineScope()
    var feedback by remember(link) { mutableStateOf<CopyFeedback>(CopyFeedback.Idle) }
    val copiedSerial = (feedback as? CopyFeedback.Copied)?.serial
    LaunchedEffect(copiedSerial) {
        if (copiedSerial == null) return@LaunchedEffect
        delay(CopyFeedback.HOLD_MS)
        feedback = feedback.expired(copiedSerial)
    }
    val fade = tween<Float>(MultiplexTokens.Motion.LiftMs, easing = MultiplexTokens.Motion.Easing)
    val copiedAlpha by animateFloatAsState(if (copiedSerial != null) 1f else 0f, fade, label = "copied")
    val interaction = remember { MutableInteractionSource() }
    OutlinedButton(
        onClick = {
            scope.launch {
                clipboard.setClipEntry(ClipEntry(ClipData.newPlainText("Watch Together invite", link)))
                feedback = feedback.copied()
                onCopied()
            }
        },
        interactionSource = interaction,
        modifier = Modifier.pressScale(interaction),
    ) {
        // Both labels keep the slot's width; only the visible one is announced.
        Box(
            Modifier.clearAndSetSemantics { contentDescription = if (copiedSerial != null) "Copied" else "Copy invite link" },
            contentAlignment = Alignment.Center,
        ) {
            ButtonLabel(Icons.Default.ContentCopy, "Copy invite", Modifier.graphicsLayer { alpha = 1f - copiedAlpha })
            ButtonLabel(Icons.Default.Check, "Copied", Modifier.graphicsLayer { alpha = copiedAlpha })
        }
    }
}

@Composable
private fun ButtonLabel(icon: ImageVector, label: String, modifier: Modifier) {
    Row(modifier, horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.quarter), verticalAlignment = Alignment.CenterVertically) {
        Icon(icon, null, Modifier.size(ButtonDefaults.IconSize))
        Text(label, maxLines = 1)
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
