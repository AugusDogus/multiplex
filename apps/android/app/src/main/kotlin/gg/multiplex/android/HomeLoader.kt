package gg.multiplex.android

import gg.multiplex.core.account.PlexSidebarPinsClient
import gg.multiplex.core.account.SidebarPins
import gg.multiplex.core.auth.Session
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Channel
import gg.multiplex.core.media.EpgGrid
import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.Library
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.errorOrNull
import gg.multiplex.core.net.valueOrNull
import gg.multiplex.core.reach.LastVisit
import gg.multiplex.core.together.Room
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Deferred
import kotlinx.coroutines.Job
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.cancel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.joinAll
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull

/** What Home opens with. Only [libraries] are required; each other part says how it failed, and is null while it is still on its way. */
data class HomeParts(
    val libraries: List<Library>,
    val pins: PlexResult<SidebarPins>?,
    val hubs: PlexResult<List<Hub>>?,
    val continueWatching: PlexResult<List<MediaItem>>?,
    /** The open rooms, which are only looked for at a start. */
    val rooms: PlexResult<List<Room>>? = null,
    /** All of it, once the parts that took too long are here; null when nothing is missing. */
    val rest: Deferred<HomeParts>? = null,
)

/**
 * A server's Live TV, or null without a DVR; [guideError] when its channels loaded but the guide did not.
 * Unless it [isAnswered], the server did not say whether it has any, and nothing may be concluded from what is missing.
 */
data class LiveTvLoad(val liveTv: LiveTv?, val guideError: PlexError? = null, val isAnswered: Boolean = true)

class HomeLoader(private val library: LibraryClient, private val sidebarPins: PlexSidebarPinsClient, private val findRooms: (suspend (Session) -> PlexResult<List<Room>>)? = null) {
    /**
     * Asks for everything at once. Without the libraries there is no Home, so their failure ends
     * the load and cancels the rest. Once there is a row to show, what is missing has [LATE_MS] to
     * come along, and is [HomeParts.rest] after that. [watchChanges] counts the watch changes servers
     * confirmed: one during the load may be missing from Continue Watching, so that is asked for again.
     */
    suspend fun load(session: Session, server: VerifiedServer, watchChanges: () -> Int): PlexResult<HomeParts> {
        val changesBefore = watchChanges()
        // This is also how one finds out whether the server is there.
        val library = library.direct(session.user.uuid)
        // Outlives this call only for what is late.
        val asking = CoroutineScope(currentCoroutineContext() + Job())
        var isLate = false
        try {
            val hasRow = CompletableDeferred<Unit>()
            fun <T> row(ask: suspend () -> PlexResult<List<T>>) = asking.async { ask().also { if (it.valueOrNull()?.isNotEmpty() == true) hasRow.complete(Unit) } }
            // Pins belong to the account, not the server; they load next to the libraries they order.
            val pins = asking.async { sidebarPins.read(session) }
            val rooms = asking.async { findRooms?.invoke(session) }
            val hubs = row { library.homeHubs(server) }
            val continueWatching = row { library.continueWatching(server) }
            val libraries = when (val loaded = library.libraries(server)) {
                is PlexResult.Err -> return loaded
                is PlexResult.Ok -> loaded.value
            }
            val resuming = suspend { if (watchChanges() == changesBefore) continueWatching.await() else library.continueWatching(server) }
            asking.launch {
                joinAll(hubs, continueWatching)
                hasRow.complete(Unit)
            }
            hasRow.await()
            val all = withTimeoutOrNull(LATE_MS) { HomeParts(libraries, pins.await(), hubs.await(), resuming(), rooms.await()) }
            if (all != null) return PlexResult.ok(all)
            isLate = true
            val rest = asking.async { HomeParts(libraries, pins.await(), hubs.await(), resuming(), rooms.await()) }
            suspend fun <T> Deferred<T>.now(): T? = if (isCompleted) await() else null
            return PlexResult.ok(HomeParts(libraries, pins.now(), hubs.now(), continueWatching.now()?.takeIf { watchChanges() == changesBefore }, rooms.now(), rest))
        } finally {
            if (!isLate) asking.cancel()
        }
    }

    /** Home as it was on [visit], or null when it was not kept. What is missing of it says nothing. Its first rows come at once, and all of them as [HomeParts.rest]. */
    suspend fun kept(visit: LastVisit): HomeParts? = coroutineScope {
        val library = library.kept(visit.user.uuid)
        suspend fun hubs() = library.homeHubs(visit.server).valueOrNull()
        val continueWatching = async { library.continueWatching(visit.server).valueOrNull().orEmpty() }
        val libraries = library.libraries(visit.server).valueOrNull()
        val parts = HomeParts(libraries.orEmpty(), PlexResult.ok(visit.pins), PlexResult.ok(visit.rows.ifEmpty { hubs().orEmpty() }), PlexResult.ok(continueWatching.await()))
        when {
            libraries == null -> null
            visit.rows.isEmpty() -> parts
            else -> parts.copy(rest = CoroutineScope(currentCoroutineContext() + Job()).async(start = CoroutineStart.LAZY) { parts.copy(hubs = PlexResult.ok(hubs() ?: visit.rows)) })
        }
    }

    /** Live TV is optional: servers without a DVR simply have no guide. A DVR that fails hides only its own channels. */
    suspend fun liveTv(server: VerifiedServer, library: LibraryClient = this.library): LiveTvLoad = coroutineScope {
        val asked = library.dvrs(server)
        val dvrs = asked.valueOrNull().orEmpty()
        if (dvrs.isEmpty()) return@coroutineScope LiveTvLoad(null, isAnswered = asked is PlexResult.Ok || (asked.errorOrNull() as? PlexError.Http)?.status in NOT_FOR_YOU)
        val now = System.currentTimeMillis()
        val start = EpgGrid.slotStart(now, MultiplexTokens.Primitive.EpgSlotMinutes)
        val end = start + GUIDE_HOURS * 3_600_000L
        val channels = dvrs.map { dvr -> async { library.channels(server, dvr) } }
        val guides = dvrs.map { dvr -> async { library.guide(server, dvr, start, end) } }.awaitAll()
        val lineups = channels.awaitAll()
        val tv = LiveTv(dvrs zip lineups.map { it.valueOrNull().orEmpty() }, emptyList(), start, end, now)
        val listed = dvrs.zip(guides).flatMap { (dvr, guide) ->
            // Two DVRs can use one name for different channels.
            guide.valueOrNull().orEmpty().filter { tv.dvr(Channel(it.channelIdentifier, it.title)) == dvr || tv.channels.none { channel -> channel.id == it.channelIdentifier } }
        }
        LiveTvLoad(tv.copy(guide = listed), guides.firstNotNullOfOrNull { it.errorOrNull() }.takeIf { listed.isEmpty() }, isAnswered = lineups.all { it is PlexResult.Ok })
    }

    private companion object {
        const val GUIDE_HOURS = 4

        /** What a server answers about its tuners to someone who may not use them, or when it knows none. */
        val NOT_FOR_YOU = setOf(403, 404)

        /** How long Home waits for a part that is slower than the others. */
        const val LATE_MS = 1_500L
    }
}
