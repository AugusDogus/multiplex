package gg.multiplex.android

import gg.multiplex.android.ui.screens.LibraryTab
import gg.multiplex.core.account.PinnedSource
import gg.multiplex.core.account.SidebarPins
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Library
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
        Library(kind, Section(key, kind.name.lowercase(), title), listOf(MediaItem(ratingKey = "item-$key", key = "/library/metadata/$key", type = "movie", title = title)))

    private val movies = library(MediaKind.Movies, "1", "Movies")
    private val tv = library(MediaKind.Tv, "2", "TV Shows")
    private val music = library(MediaKind.Music, "3", "Music")
    private val anime = library(MediaKind.Tv, "7", "Anime")
    private val libraries = listOf(movies, tv, music, anime)

    private fun pin(server: VerifiedServer, library: Library) = PinnedSource.of(server, library.section)

    private fun labels(pins: List<PinnedSource>, hasDownloads: Boolean = false) =
        LibraryTab.available(libraries, den.machineIdentifier, pins, hasLiveTv = true, hasDownloads = hasDownloads).map { it.label }

    @Test
    fun `pinned libraries lead the tabs in exact plex pin order, then the rest in server order`() {
        val pins = SidebarPins.Empty.pin(pin(den, anime)).pin(pin(cabin, movies)).pin(pin(den, movies)).pinned
        assertEquals(listOf("Anime", "Movies", "TV Shows", "Music", "Live TV", "Downloads"), labels(pins, hasDownloads = true))
        // Another server's pin with the same section key never reorders this server.
        assertEquals(listOf("Movies", "TV Shows", "Music", "Anime", "Live TV"), labels(listOf(pin(cabin, anime))))
        // Two show libraries stay two tabs.
        val ids = LibraryTab.available(libraries, den.machineIdentifier, emptyList(), hasLiveTv = false, hasDownloads = false).map { it.id }
        assertEquals(listOf("section:1", "section:2", "section:3", "section:7"), ids)
        assertEquals(listOf(anime, movies), LibraryTab.pinnedLibraries(libraries, den.machineIdentifier, pins))
    }

    @Test
    fun `pins for missing sections or other providers are ignored`() {
        val gone = pin(den, library(MediaKind.Movies, "99", "Gone"))
        val discover = PinnedSource.parse(
            JsonObject(pin(den, anime).raw + ("providerIdentifier" to JsonPrimitive("tv.plex.provider.discover"))),
        )
        val pins = listOfNotNull(gone, discover, pin(den, tv))
        assertEquals(listOf("TV Shows", "Movies", "Music", "Anime", "Live TV"), labels(pins))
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
        assertEquals(listOf("Movies", "TV Shows", "Music", "Anime", "Live TV"), labels(both.sources))

        val rolledBack = both.fail(unpin)
        assertEquals(listOf("Anime", "Movies", "TV Shows", "Music"), rolledBack.sources.map { it.title })
        assertEquals(listOf("Anime", "Movies", "TV Shows", "Music", "Live TV"), labels(rolledBack.sources))
        assertTrue(rolledBack.isSaving(pin(den, music).identity))
        assertFalse(rolledBack.isSaving(pin(den, anime).identity))
    }
}
