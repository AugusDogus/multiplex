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
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.cancelChildren
import kotlinx.coroutines.coroutineScope

/** What Home opens with. Only [libraries] are required; each other part says how it failed. */
data class HomeParts(
    val libraries: List<Library>,
    val pins: PlexResult<SidebarPins>,
    val hubs: PlexResult<List<Hub>>,
    val continueWatching: PlexResult<List<MediaItem>>,
    val liveTv: LiveTvLoad,
)

/** A server's Live TV, or null without a DVR; [guideError] when its channels loaded but the guide did not. */
data class LiveTvLoad(val liveTv: LiveTv?, val guideError: PlexError? = null)

class HomeLoader(private val library: LibraryClient, private val sidebarPins: PlexSidebarPinsClient) {
    /**
     * Asks for everything at once. Without the libraries there is no Home, so their failure ends
     * the load and cancels the rest. [watchChanges] counts the watch changes servers confirmed: one
     * during the load may be missing from Continue Watching, so that is asked for again.
     */
    suspend fun load(session: Session, server: VerifiedServer, watchChanges: () -> Int): PlexResult<HomeParts> = coroutineScope {
        val changesBefore = watchChanges()
        // This is also how one finds out whether the server is there.
        val library = library.direct(session.user.uuid)
        // Pins belong to the account, not the server; they load next to the libraries they order.
        val pins = async { sidebarPins.read(session) }
        val hubs = async { library.homeHubs(server) }
        val continueWatching = async { library.continueWatching(server) }
        val liveTv = async { liveTv(server, library) }
        when (val libraries = library.libraries(server)) {
            is PlexResult.Err -> {
                coroutineContext.cancelChildren()
                libraries
            }
            is PlexResult.Ok -> {
                val parts = HomeParts(libraries.value, pins.await(), hubs.await(), continueWatching.await(), liveTv.await())
                PlexResult.ok(if (watchChanges() == changesBefore) parts else parts.copy(continueWatching = library.continueWatching(server)))
            }
        }
    }

    /** Home of [server] as [profile] last saw it, or null when it was not kept. What is missing of it says nothing. */
    suspend fun kept(profile: String, server: VerifiedServer, pins: SidebarPins): HomeParts? {
        val library = library.kept(profile)
        val libraries = library.libraries(server).valueOrNull() ?: return null
        return HomeParts(
            libraries,
            PlexResult.ok(pins),
            PlexResult.ok(library.homeHubs(server).valueOrNull().orEmpty()),
            PlexResult.ok(library.continueWatching(server).valueOrNull().orEmpty()),
            LiveTvLoad(liveTv(server, library).liveTv),
        )
    }

    /** Live TV is optional: servers without a DVR simply have no guide. A DVR that fails hides only its own channels. */
    suspend fun liveTv(server: VerifiedServer, library: LibraryClient = this.library): LiveTvLoad = coroutineScope {
        val dvrs = library.dvrs(server).valueOrNull().orEmpty()
        if (dvrs.isEmpty()) return@coroutineScope LiveTvLoad(null)
        val now = System.currentTimeMillis()
        val start = EpgGrid.slotStart(now, MultiplexTokens.Primitive.EpgSlotMinutes)
        val end = start + GUIDE_HOURS * 3_600_000L
        val channels = dvrs.map { dvr -> async { library.channels(server, dvr).valueOrNull().orEmpty() } }
        val guides = dvrs.map { dvr -> async { library.guide(server, dvr, start, end) } }.awaitAll()
        val tv = LiveTv(dvrs zip channels.awaitAll(), emptyList(), start, end, now)
        val listed = dvrs.zip(guides).flatMap { (dvr, guide) ->
            // Two DVRs can use one name for different channels.
            guide.valueOrNull().orEmpty().filter { tv.dvr(Channel(it.channelIdentifier, it.title)) == dvr || tv.channels.none { channel -> channel.id == it.channelIdentifier } }
        }
        LiveTvLoad(tv.copy(guide = listed), guides.firstNotNullOfOrNull { it.errorOrNull() }.takeIf { listed.isEmpty() })
    }

    private companion object {
        const val GUIDE_HOURS = 4
    }
}
