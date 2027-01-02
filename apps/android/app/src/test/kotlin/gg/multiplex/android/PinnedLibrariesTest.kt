package gg.multiplex.android

import gg.multiplex.core.account.PinnedSource
import gg.multiplex.core.account.SidebarPins
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Library
import gg.multiplex.core.media.LibraryCategory
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.Section
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class PinnedLibrariesTest {
    private val den = VerifiedServer("Den", "machine-den", "https://den.plex.direct:32400", "den-token", local = true, relay = false, owned = true)
    private val cabin = VerifiedServer("Cabin", "machine-cabin", "https://cabin.plex.direct:32400", "cabin-token", local = false, relay = false)

    private fun library(kind: MediaKind, key: String, title: String) =
        Library(kind, Section(key, SECTION_TYPES.getValue(kind), title), listOf(MediaItem(ratingKey = "item-$key", key = "/library/metadata/$key", type = "movie", title = title)))

    private val movies = library(MediaKind.Movies, "1", "Movies")
    private val tv = library(MediaKind.Tv, "2", "TV Shows")
    private val music = library(MediaKind.Music, "3", "Music")
    private val anime = library(MediaKind.Tv, "7", "Anime")
    private val libraries = LibrarySource.of(den, listOf(movies, tv, music, anime).map { it.section }, hasLiveTv = true)

    private fun pin(server: VerifiedServer, library: Library) = PinnedSource.of(server, library.section)

    private fun labels(pins: List<PinnedSource>) = LibrarySource.pinned(libraries, pins).map { it.title }

    @Test
    fun `favorites are the pinned libraries in exact plex pin order, from every server that is listed`() {
        val pins = SidebarPins.Empty.pin(pin(den, anime)).pin(pin(cabin, movies)).pin(pin(den, movies)).pinned
        assertEquals(listOf("Anime", "Movies"), labels(pins))
        val both = libraries + LibrarySource.of(cabin, listOf(movies.section), hasLiveTv = false)
        assertEquals(listOf("Den" to "Anime", "Cabin" to "Movies", "Den" to "Movies"), LibrarySource.pinned(both, pins).map { it.place to it.title })
    }

    @Test
    fun `a server lists its libraries in its own order, with Live TV only when it has channels`() {
        assertEquals(listOf("Movies", "TV Shows", "Music", "Anime", "Live TV"), libraries.map { it.title })
        val sections = listOf(movies.section, Section("3", "livetv", "Live TV"), Section("9", "podcast", "Podcasts"))
        assertEquals(listOf("Movies"), LibrarySource.of(den, sections, hasLiveTv = false).map { it.title })
        assertEquals(LibraryRef("machine-den", "live-tv"), libraries.last().ref)
        assertNull("Live TV has no sidebar entry to pin", libraries.last().pin)
    }

    @Test
    fun `the Library tab reopens the last library, else the first pin, else the first library`() {
        val pins = listOf(pin(den, tv))
        assertEquals("Anime", LibrarySource.opening(LibraryRef("machine-den", "7"), libraries, pins)?.title)
        assertEquals("a library that is gone falls back", "TV Shows", LibrarySource.opening(LibraryRef("machine-den", "99"), libraries, pins)?.title)
        assertEquals("Movies", LibrarySource.opening(null, libraries, emptyList())?.title)
        assertNull(LibrarySource.opening(null, emptyList(), pins))
        val ref = LibraryRef("machine-den", "7")
        assertEquals(ref, LibraryRef.parse(ref.saved))
        assertNull(LibraryRef.parse("machine-den"))
    }

    @Test
    fun `pins for missing sections or other providers are ignored`() {
        val gone = pin(den, library(MediaKind.Movies, "99", "Gone"))
        val discover = PinnedSource.parse(
            JsonObject(pin(den, anime).raw + ("providerIdentifier" to JsonPrimitive("tv.plex.provider.discover"))),
        )
        assertEquals(listOf("TV Shows"), labels(listOfNotNull(gone, discover, pin(den, tv))))
    }

    @Test
    fun `pinning shows at once, then folds into what plex saved`() {
        val start = PinnedLibraries(SidebarPins.Empty.pin(pin(den, movies)))
        val change = start.toggle(pin(den, anime))
        assertEquals(PinChange(pin(den, anime), pinned = true), change)
        val pending = start.request(requireNotNull(change))
        assertEquals(listOf("Movies", "Anime"), pending.sources.map { it.title })
        assertTrue(pending.isSaving(pin(den, anime).identity))
        // A second tap while saving is ignored rather than racing the first.
        assertNull(pending.toggle(pin(den, anime)))

        // Plex saved it alongside a pin made in another app meanwhile.
        val saved = SidebarPins.Empty.pin(pin(den, movies)).pin(pin(den, tv)).pin(pin(den, anime))
        val done = pending.confirm(change, saved)
        assertEquals(listOf("Movies", "TV Shows", "Anime"), done.sources.map { it.title })
        assertFalse(done.isSaving(pin(den, anime).identity))
        assertTrue(done.isPinned(pin(den, anime).identity))
    }

    @Test
    fun `a failed unpin rolls the library back to its pinned position without dropping other pending taps`() {
        val start = PinnedLibraries(SidebarPins.Empty.pin(pin(den, anime)).pin(pin(den, movies)).pin(pin(den, tv)))
        val unpin = requireNotNull(start.toggle(pin(den, anime)))
        assertFalse(unpin.pinned)
        val pinMusic = requireNotNull(start.request(unpin).toggle(pin(den, music)))
        val both = start.request(unpin).request(pinMusic)
        assertEquals(listOf("Movies", "TV Shows", "Music"), both.sources.map { it.title })
        assertEquals(listOf("Movies", "TV Shows", "Music"), labels(both.sources))

        val rolledBack = both.fail(unpin)
        assertEquals(listOf("Anime", "Movies", "TV Shows", "Music"), rolledBack.sources.map { it.title })
        assertEquals(listOf("Anime", "Movies", "TV Shows", "Music"), labels(rolledBack.sources))
        assertTrue(rolledBack.isSaving(pin(den, music).identity))
        assertFalse(rolledBack.isSaving(pin(den, anime).identity))
    }

    private companion object {
        val SECTION_TYPES = mapOf(MediaKind.Movies to "movie", MediaKind.Tv to "show", MediaKind.Music to "artist")
    }

    @Test
    fun `Search shows the pinned film and show libraries of the open server, or its first three`() {
        fun on(server: VerifiedServer) = LibrarySource.of(server, listOf("movie", "artist", "show", "show", "movie").mapIndexed { index, type -> Section("$index", type, "$type $index") }, hasLiveTv = true)
        val den = VerifiedServer("Den", "den", "https://den", "t", local = true, relay = false)
        val all = on(den.copy(machineIdentifier = "cabin")) + on(den)
        fun shown(vararg pinned: LibrarySource.OnServer) = LibrarySource.browsed(den, all, pinned.mapNotNull { it.pin }).map { it.title }
        assertEquals(listOf("movie 0", "show 2", "show 3"), shown())
        assertEquals(listOf("movie 4", "show 2"), shown(on(den)[4], on(den)[1], on(den)[2]))
        assertEquals("pins on another server say nothing here", listOf("movie 0", "show 2", "show 3"), shown(all.first()))
    }

    @Test
    fun `Search begins with the familiar categories, then follows the server`() {
        fun shown(vararg titles: String) = browsedCategories(titles.map { LibraryCategory("/all?genre=$it", it) }).map { it.title }
        assertEquals(
            listOf("action", "Drama", "Science Fiction", "Mystery", "4-Koma manga", "Air force"),
            shown("4-Koma manga", "action", "Air force", "Angst", "Drama", "Mystery", "Science Fiction", "Yakuza"),
        )
        assertEquals("no more than six", listOf("Action", "Comedy", "Drama", "Science Fiction", "Horror", "Animation"), shown("Adventure", "Animation", "Action", "Comedy", "Drama", "Horror", "Science Fiction"))
        assertEquals("another language keeps its order", listOf("Abenteuer", "Komödie"), shown("Abenteuer", "Komödie"))
    }
}
