package gg.multiplex.android.ui

import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.TogetherState

/** What following a Watch Together room needs from whichever shell is showing it. */
internal interface RoomNavigation {
    /** The room whose lobby has already opened by itself, so coming back never reopens it. */
    var enteredRoom: String?

    /** Whether the lobby is what the viewer is looking at. */
    val inLobby: Boolean
    var playerOpen: Boolean

    /** Shows the lobby over whatever is open. */
    fun openLobby()
    fun closeLobby()
}

/** Opens a room's lobby once when it is created or joined, and closes it when the room is left. */
@Composable
internal fun EnterRoom(room: TogetherState.InRoom?, nav: RoomNavigation) {
    val id = room?.room?.id
    LaunchedEffect(id) {
        if (id == null) {
            nav.enteredRoom = null
            nav.closeLobby()
        } else if (nav.enteredRoom != id) {
            nav.enteredRoom = id
            nav.playerOpen = false
            nav.openLobby()
        }
    }
}

/**
 * Takes a waiting lobby into the player when the room starts, whoever started it. Leaving the
 * player while the room goes on stays left: only the room starting again opens it.
 */
@Composable
internal fun FollowRoom(room: TogetherState.InRoom, viewModel: AppViewModel, nav: RoomNavigation) {
    val snapshot by room.session.state.collectAsStateWithLifecycle()
    // The snapshot is read first: it is what recomposes this, and the session flag alone would not.
    val playing = !snapshot.machine.paused && room.session.hasAuthoritativeState
    LaunchedEffect(room.session, playing) {
        if (playing && room.itemRatingKey != null && nav.inLobby && !nav.playerOpen) {
            viewModel.reopenRoomVideo()
            nav.playerOpen = true
        }
    }
}
