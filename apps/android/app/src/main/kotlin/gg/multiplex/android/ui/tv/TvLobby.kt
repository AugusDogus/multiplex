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
import gg.multiplex.android.Home
import gg.multiplex.android.Remote
import gg.multiplex.android.RoomStart
import gg.multiplex.android.TogetherState
import gg.multiplex.android.WatchTogether
import gg.multiplex.android.ui.screens.Avatar
import gg.multiplex.android.ui.screens.WATCH_TOGETHER
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.account.Friend
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.together.LobbyRoster
import gg.multiplex.core.together.Participant
import gg.multiplex.core.together.ParticipantStatus
import gg.multiplex.tokens.MultiplexTokens

/** Someone in the lobby, and what to say about them. */
internal data class Seat(val participant: Participant, val ready: Boolean) {
    val line: String get() = if (participant.status == ParticipantStatus.InLobby) (if (ready) "Ready" else "Getting ready") else participant.status.label
}

/** The lobby's actions in order: a dropped room is rejoined first, Start is the host's, and only a room with a video can be opened. */
internal fun lobbyActions(start: RoomStart, playing: Boolean, hasVideo: Boolean): List<String> = listOfNotNull(
    when {
        start == RoomStart.Reconnect -> "Reconnect"
        !hasVideo -> null
        playing -> "Join"
        // Anyone may open the room's video while it waits, as from any other Plex app.
        start == RoomStart.WaitingForHost -> "Open Player"
        else -> "Start"
    },
    "Invite",
    "Leave",
)

private fun seats(room: TogetherState.InRoom, snapshot: RoomSnapshot, playing: Boolean, home: Home, friends: List<Friend>): List<Seat> {
    fun roster(names: Collection<String>) = LobbyRoster.of(room.room.users, names, playing, home.session.user, friends)
    // The roster matches seats to people; asked about the ready seats alone, it says who is ready.
    val ready = roster(snapshot.seats.filterValues { it.isReady == true }.keys).filter { it.status != ParticipantStatus.Invited && !it.isYou }.map { it.key }.toSet()
    val youReady = snapshot.seats[snapshot.machine.localDeviceId]?.isReady == true
    return roster(snapshot.seats.keys).map { Seat(it, if (it.isYou) youReady else it.key in ready) }
}

/** The room before, and between, playback: what it plays, who is here and ready, and the host's Start. */
@Composable
internal fun TvLobbyPage(home: Home, viewModel: AppViewModel, nav: TvNavigator, active: Boolean) {
    val together by viewModel.together.collectAsStateWithLifecycle()
    val room = together as? TogetherState.InRoom ?: return
    val media by viewModel.roomMedia.collectAsStateWithLifecycle()
    val friends by viewModel.friends.collectAsStateWithLifecycle()
    val snapshot by room.session.state.collectAsStateWithLifecycle()
    val shown = media[room.room.id]
    val playing = snapshot.link == LinkState.Open && !snapshot.machine.paused
    val people = seats(room, snapshot, playing, home, (friends as? Remote.Loaded)?.value.orEmpty())
    val start = WatchTogether.start(snapshot, room.hostUsername)
    val hint = WatchTogether.lobbyHint(start, alone = people.size <= 1, everyoneHere = people.none { it.participant.status == ParticipantStatus.Invited }, playing = playing)
    val actions = lobbyActions(start, playing, hasVideo = shown != null)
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
                        "Start" -> TvButton(spot, action, viewModel::startRoom, icon = Icons.Default.PlayArrow, busy = start == RoomStart.WaitingForReady)
                        else -> TvButton(spot, action, openPlayer, icon = Icons.Default.PlayArrow)
                    }
                }
                Text(hint, Modifier.padding(start = Tv.half), style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary, maxLines = 1)
            }
            ShelfTitle("Who's Here")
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
        Text(if (person.isYou) "${person.name} (You)" else person.name, style = MaterialTheme.typography.labelLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(Tv.quarter)) {
            Box(Modifier.size(Tv.half).background(color, CircleShape))
            Text(seat.line, style = MaterialTheme.typography.labelMedium, color = palette.textSecondary, maxLines = 1)
        }
    }
}
