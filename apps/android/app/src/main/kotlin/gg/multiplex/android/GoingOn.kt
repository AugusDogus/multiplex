package gg.multiplex.android

import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.core.account.FriendsClient
import gg.multiplex.core.auth.Session
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.map
import gg.multiplex.core.playback.AutoPlay
import gg.multiplex.core.playback.PlayerPrompt
import gg.multiplex.core.together.Room
import gg.multiplex.core.together.RoomInput
import gg.multiplex.core.together.RoomService
import gg.multiplex.core.together.TogetherClient

/** What this viewer does about the next episode of their room. */
sealed interface GoingOn {
    data object Staying : GoingOn

    /** [next] is on its way: its room is found or made, and the video loads. */
    data class Opening(val next: MediaItem) : GoingOn

    /** [next] did not open. The viewer is still in the room, which works, and can try again. */
    data class Failed(val next: MediaItem) : GoingOn

    /** The others went on to [next] while this viewer sat in the lobby. */
    data class LeftBehind(val next: MediaItem) : GoingOn

    companion object {
        /** How long after its end a room takes along a player that never got there. */
        private const val STUCK_MS = 3_000L

        /** Whether Up Next is up at [positionMs] of [item], so that whoever presses Play Now takes this viewer along. */
        fun isOffered(item: MediaItem, next: MediaItem?, positionMs: Long, durationMs: Long?): Boolean =
            PlayerPrompt.at(item, positionMs, durationMs, next) is PlayerPrompt.UpNext || AutoPlay.at(next, positionMs, durationMs, enabled = true) != AutoPlay.Idle

        /**
         * Whether a room's episode is in its last seconds, or over. Its next one stays on offer there even after
         * the credits, for whoever stayed and wants to go after the others.
         */
        fun isEnding(status: PlaybackStatus.Active): Boolean = status.durationMs?.let { status.positionMs >= it - AutoPlay.COUNTDOWN_MS } == true

        /** Whether the room has played out, which a player that is still loading has not. */
        fun isOver(roomMs: Long, durationMs: Long?): Boolean = durationMs != null && roomMs > durationMs + STUCK_MS
    }
}

/** Watch Together as [session]'s account sees it. */
class AccountRooms(private val session: Session, private val together: TogetherClient, private val friends: FriendsClient) : RoomService {
    override val userId get() = session.user.id
    override suspend fun list(): PlexResult<List<Room>> = together.list(session)
    override suspend fun get(id: String): PlexResult<Room> = together.get(session, id)
    override suspend fun create(input: RoomInput): PlexResult<Room> = together.create(session, input)
    override suspend fun leave(id: String): PlexResult<Unit> = together.leave(session, id)
    override suspend fun friends(): PlexResult<List<Long>> = friends.friends(session).map { found -> found.map { it.id } }
}
