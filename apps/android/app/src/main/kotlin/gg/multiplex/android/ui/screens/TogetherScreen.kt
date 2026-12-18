package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.TogetherState
import gg.multiplex.android.ui.primitives.MultiplexRoom
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.net.PlexResult

/** Watch Together lobby (rooms on together.plex.tv) and the live room with seats, chat and reactions. */
@Composable
fun TogetherScreen(viewModel: AppViewModel, home: Home, onWatch: () -> Unit) {
    val state by viewModel.together.collectAsStateWithLifecycle()
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    when (val s = state) {
        is TogetherState.InRoom -> {
            val snapshot by s.session.state.collectAsStateWithLifecycle()
            Column(Modifier.fillMaxSize().safeDrawingPadding()) {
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
            LaunchedEffect(Unit) { viewModel.refreshRooms() }
            Column(Modifier.fillMaxSize().safeDrawingPadding().padding(spacing.gutter), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text("Watch Together", style = MaterialTheme.typography.titleLarge, color = palette.textPrimary, modifier = Modifier.weight(1f))
                    OutlinedButton(onClick = viewModel::refreshRooms, enabled = !s.loading) { Text(if (s.loading) "Refreshing" else "Refresh") }
                }
                if (s.rooms.isEmpty() && !s.loading) {
                    Text("No open rooms. Start one from any movie or episode with Watch Together.", style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary)
                }
                LazyColumn {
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

private fun report(viewModel: AppViewModel, result: PlexResult<Unit>) {
    if (result is PlexResult.Err) viewModel.notify(result.error.message)
}
