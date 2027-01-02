package gg.multiplex.android.ui.tv

import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.repeatOnLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.LiveTv
import gg.multiplex.android.Remote
import gg.multiplex.android.RoomMedia
import gg.multiplex.android.RoomRequest
import gg.multiplex.android.TogetherState
import gg.multiplex.android.Watchlist
import gg.multiplex.android.ui.isServerAway
import gg.multiplex.android.ui.screens.CONTINUE_WATCHING
import gg.multiplex.android.ui.screens.WATCHLIST
import gg.multiplex.android.ui.screens.WATCH_TOGETHER
import gg.multiplex.android.ui.screens.homeRooms
import gg.multiplex.android.ui.screens.roomPeople
import gg.multiplex.android.ui.screens.watchlistShelf
import gg.multiplex.core.account.Friend
import gg.multiplex.core.discover.WatchlistItem
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Channel
import gg.multiplex.core.media.EpgAiring
import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.MediaFormat
import kotlinx.coroutines.delay

internal const val ON_NOW = "On Now"

/** How many channels On Now lists before the guide is the better place to look. */
private const val MAX_ON_NOW = 20

/** What [channel] is showing at [nowMs]. */
internal fun airingNow(guide: List<EpgAiring>, channel: Channel, nowMs: Long): EpgAiring? =
    guide.firstOrNull { it.channelIdentifier == channel.id && nowMs in it.startsAtMs until it.endsAtMs }

internal fun timeLeftOn(airing: EpgAiring, nowMs: Long): String =
    if (!airing.isTimed) "On now" else MediaFormat.remainingTime(airing.endsAtMs - airing.startsAtMs, (nowMs - airing.startsAtMs).coerceAtLeast(0))

internal fun progressOf(airing: EpgAiring, nowMs: Long): Float =
    ((nowMs - airing.startsAtMs).toFloat() / (airing.endsAtMs - airing.startsAtMs)).coerceIn(0f, 1f)

/** A server row as a shelf, ending in the way to everything it stands for when it holds only the first few. */
internal fun hubShelf(hub: Hub, server: VerifiedServer, key: String): TvShelf {
    val items = hub.items.distinctBy { it.ratingKey }
    val cards = items.map { TvCardModel.Title(server, it, if (hub.isContinueWatching) CardShape.Still else CardShape.of(it.type), siblings = items) }
    val more = hub.fullKey?.let { path -> cards.lastOrNull()?.let { TvCardModel.More(server, hub.title, path, it.shape) } }
    return TvShelf(key, hub.title, cards + listOfNotNull(more))
}

/** Hubs as shelves; a server can send the same identifier twice, and a shelf's key must be its own. */
internal fun hubShelves(hubs: List<Hub>, server: VerifiedServer, prefix: String = ""): List<TvShelf> =
    hubs.mapIndexed { index, hub -> hubShelf(hub, server, "$prefix${hub.hubIdentifier ?: hub.title}#$index") }

/** Home's shelves, top to bottom. One with nothing in it is not there. */
internal fun homeShelves(
    home: Home,
    together: TogetherState,
    media: Map<String, RoomMedia>,
    request: RoomRequest?,
    watchlist: List<WatchlistItem>,
    nowMs: Long,
    awaiting: String?,
    friends: Remote<List<Friend>> = Remote.Idle,
): List<TvShelf> {
    val server = home.server
    val rooms = homeRooms(together).map { room ->
        TvCardModel.OpenRoom(
            room,
            media[room.id],
            people = roomPeople(room, home.session.user, friends),
            joined = (together as? TogetherState.InRoom)?.room?.id == room.id,
            opening = request == RoomRequest.Joining(room.id),
        )
    }
    val resuming = home.continueWatching.distinctBy { it.ratingKey }.map { TvCardModel.Title(server, it, CardShape.Still) }
    val listed = watchlist.map { entry -> Watchlist.match(entry, home.libraries)?.let { TvCardModel.Title(server, it) } ?: TvCardModel.Listed(server, entry) }.distinctBy { it.key }
    return (
        listOf(
            TvShelf("rooms", WATCH_TOGETHER, rooms, captioned = true),
            TvShelf("continue", CONTINUE_WATCHING, resuming),
            TvShelf("watchlist", WATCHLIST, listed),
            TvShelf("on-now", ON_NOW, home.liveTv?.let { onNow(it, server, nowMs, awaiting) }.orEmpty(), captioned = true),
        ) + hubShelves(home.hubs, server)
    ).filter { it.cards.isNotEmpty() }
}

private fun onNow(tv: LiveTv, server: VerifiedServer, nowMs: Long, awaiting: String?): List<TvCardModel> =
    tv.channels.asSequence().distinctBy { it.id }.mapNotNull { channel ->
        airingNow(tv.guide, channel, nowMs)?.let { airing ->
            TvCardModel.OnAir(server, tv.dvr(channel), channel, airing, timeLeftOn(airing, nowMs), progressOf(airing, nowMs), tuning = awaiting == airing.ratingKey)
        }
    }.take(MAX_ON_NOW).toList()

/** How often Home looks for rooms friends opened or closed, and how often the time on it moves. */
private const val ROOM_REFRESH_MS = 10_000L
internal const val CLOCK_MS = 30_000L

/** The time, moving often enough for a program's remaining minutes. */
@Composable
internal fun rememberNow(): Long {
    var now by remember { mutableLongStateOf(System.currentTimeMillis()) }
    LaunchedEffect(Unit) {
        while (true) {
            delay(CLOCK_MS)
            now = System.currentTimeMillis()
        }
    }
    return now
}

@Composable
internal fun TvHomePage(home: Home, viewModel: AppViewModel, nav: TvNavigator, active: Boolean) {
    val watchlist by viewModel.watchlist.collectAsStateWithLifecycle()
    val together by viewModel.together.collectAsStateWithLifecycle()
    val request by viewModel.roomRequest.collectAsStateWithLifecycle()
    val media by viewModel.roomMedia.collectAsStateWithLifecycle()
    val now = rememberNow()
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    // Friends open and close rooms while Home is on screen, and there is no push to say so.
    LaunchedEffect(lifecycle, home.scope) {
        lifecycle.repeatOnLifecycle(Lifecycle.State.RESUMED) {
            while (true) {
                viewModel.refreshRooms()
                delay(ROOM_REFRESH_MS)
            }
        }
    }
    // What is on changes while nobody presses anything, and the guide it is read from runs out.
    LaunchedEffect(home.scope, now / LiveTv.MAX_AGE_MS) { if (home.liveTv != null) viewModel.liveTv(home.server) }
    val friends by viewModel.friends.collectAsStateWithLifecycle()
    val hasRooms = homeRooms(together).isNotEmpty()
    // Whose faces are on the rooms.
    LaunchedEffect(hasRooms) { if (hasRooms) viewModel.loadFriends() }
    val shelves = remember(home, together, media, request, watchlist, now, nav.awaiting, friends) { homeShelves(home, together, media, request, watchlistShelf(watchlist), now, nav.awaiting, friends) }
    val unknown = shelves.isEmpty() && isServerAway()
    TvShelfPage(nav.focus(TvPage.Home), active, shelves.takeUnless { unknown }, nav, viewModel, empty = "Nothing on ${home.server.name} yet. Movies and shows appear here once they are added.", isAway = unknown, label = "Loading ${home.server.name}", lead = CardShape.Still)
}
