package gg.multiplex.android.ui.tv

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.Logout
import androidx.compose.material.icons.filled.PersonAdd
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.GoingOn
import gg.multiplex.android.Home
import gg.multiplex.android.Remote
import gg.multiplex.android.RoomStart
import gg.multiplex.android.Seat
import gg.multiplex.android.TogetherState
import gg.multiplex.android.WatchTogether
import gg.multiplex.android.ui.screens.Avatar
import gg.multiplex.android.ui.screens.FOLLOW
import gg.multiplex.android.ui.screens.nextOutOfReach
import gg.multiplex.android.ui.screens.WATCH_TOGETHER
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.together.ParticipantStatus
import gg.multiplex.tokens.MultiplexTokens

/** The lobby's actions in order: a dropped room is rejoined first, only a room with a video can be started, and Plex lets only the host invite.
 * Following those who [haveGoneOn] to the next episode comes first. */
internal fun lobbyActions(start: RoomStart, playing: Boolean, hasVideo: Boolean, hosting: Boolean, haveGoneOn: Boolean = false): List<String> = listOfNotNull(
    FOLLOW.takeIf { haveGoneOn },
    when {
        start == RoomStart.Reconnect -> "Reconnect"
        !hasVideo -> null
        playing -> "Join"
        else -> "Start"
    },
    "Invite".takeIf { hosting },
    "Leave",
)

/** The room before, and between, playback: what it plays, who is here and ready, and Start. */
@Composable
internal fun TvLobbyPage(home: Home, viewModel: AppViewModel, nav: TvNavigator, active: Boolean) {
    val together by viewModel.together.collectAsStateWithLifecycle()
    val room = together as? TogetherState.InRoom ?: return
    val media by viewModel.roomMedia.collectAsStateWithLifecycle()
    val friends by viewModel.friends.collectAsStateWithLifecycle()
    val snapshot by room.session.state.collectAsStateWithLifecycle()
    val shown = media[room.room.id]
    val playing = snapshot.link == LinkState.Open && !snapshot.machine.paused
    val people = Seat.of(room.room, snapshot, home.session.user, (friends as? Remote.Loaded)?.value.orEmpty())
    val start = WatchTogether.start(snapshot.link)
    val goingOn by viewModel.goingOn.collectAsStateWithLifecycle()
    val following = nextOutOfReach(goingOn)
    val hint = following?.let { next -> WatchTogether.goneOnHint(next, snapshot.seats.size > 1) } ?: WatchTogether.lobbyHint(start, people, playing)
    val actions = lobbyActions(start, playing, hasVideo = shown != null, hosting = room.hosting, haveGoneOn = following != null)
    val stage = shown?.let { TvStage.of(it.server, it.item, page = true) } ?: TvStage(null, room.room.title.ifBlank { WATCH_TOGETHER }, summary = "This room's video is not available to you, so playback cannot open here.")
    OnStage(stage)
    val openPlayer = {
        viewModel.reopenRoomVideo()
        nav.playerOpen = true
    }
    TvFocusScope(nav.focus(TvPage.Lobby), listOf(FocusRow("lobby", actions, start = true)), active, Modifier.fillMaxSize(), onEdge = menuEdge(nav)) {
        TvTitleBlock(stage, Modifier.padding(start = Tv.inset, top = titleTop(tabbed = false)))
        Column(Modifier.padding(start = Tv.inset, top = Tv.shelfTop), Arrangement.spacedBy(Tv.gap)) {
            Row(horizontalArrangement = Arrangement.spacedBy(Tv.half), verticalAlignment = Alignment.CenterVertically) {
                actions.forEach { action ->
                    val spot = FocusSpot("lobby", action)
                    when (action) {
                        "Invite" -> TvButton(spot, action, { nav.openPanel(TvPanel.Invite) }, icon = Icons.Default.PersonAdd)
                        "Leave" -> TvButton(spot, action, viewModel::leaveRoom, icon = Icons.AutoMirrored.Filled.Logout)
                        "Reconnect" -> TvButton(spot, action, viewModel::reconnectRoom, icon = Icons.Default.Refresh)
                        FOLLOW -> TvButton(spot, action, { following?.let(viewModel::playNext) }, icon = Icons.Default.PlayArrow, busy = goingOn is GoingOn.Opening)
                        "Start" -> TvButton(spot, action, { viewModel.startRoom(); if (room.arriving) openPlayer() }, icon = Icons.Default.PlayArrow, busy = start == RoomStart.Connecting)
                        else -> TvButton(spot, action, openPlayer, icon = Icons.Default.PlayArrow)
                    }
                }
            }
            // On a line of its own: beside the buttons it ran on over the picture.
            Text(hint, style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary, maxLines = 1)
            ShelfTitle("Participants")
            Row(horizontalArrangement = Arrangement.spacedBy(Tv.gap)) { people.take(MAX_SEATS).forEach { Person(it) } }
        }
    }
}

private const val MAX_SEATS = MultiplexTokens.Primitive.RoomSeatsMax

@Composable
private fun Person(seat: Seat) {
    val palette = Multiplex.palette
    val person = seat.participant
    val color = when {
        person.status == ParticipantStatus.Invited -> palette.textTertiary
        person.status == ParticipantStatus.Watching || seat.ready -> palette.syncActive
        else -> palette.warning
    }
    val photo = Tv.action * 2
    Column(Modifier.width(photo + Tv.gap).semantics(mergeDescendants = true) {}, Arrangement.spacedBy(Tv.quarter), Alignment.CenterHorizontally) {
        Box(Modifier.border(Tv.quarter / 2, color, CircleShape).padding(Tv.quarter)) { Avatar(person.name, person.thumb, photo) }
        Text(seat.name, style = MaterialTheme.typography.labelLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(Tv.quarter)) {
            Box(Modifier.size(Tv.half).background(color, CircleShape))
            Text(seat.status, style = MaterialTheme.typography.labelMedium, color = palette.textSecondary, maxLines = 1)
        }
    }
}
