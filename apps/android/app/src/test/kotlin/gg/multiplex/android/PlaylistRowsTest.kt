package gg.multiplex.android

import androidx.compose.ui.graphics.Color
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.ui.primitives.plateFor
import gg.multiplex.android.ui.screens.LocalCopy
import gg.multiplex.android.ui.screens.canArrange
import gg.multiplex.android.ui.screens.contentsLine
import gg.multiplex.android.ui.screens.isFilmList
import gg.multiplex.android.ui.screens.linesWith
import gg.multiplex.android.ui.screens.rowLine
import gg.multiplex.android.ui.screens.rowPicture
import gg.multiplex.android.ui.screens.shortStatus
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.net.PlexError
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Playlists as lists, downloads as posters, and the boxes channel logos stand in. */
class PlaylistRowsTest {
    private val film = MediaItem("1", "/library/metadata/1", "movie", "Heat", year = 1995, thumb = "/poster", art = "/art")
    private val episode = MediaItem("3", "/library/metadata/3", "episode", "Freedom Day", grandparentTitle = "Silo", parentIndex = 1, index = 1, thumb = "/still", grandparentThumb = "/show")
    private val song = MediaItem("5", "/library/metadata/5", "track", "Tone")
    private val playlist = MediaItem("801", "/playlists/801/items", "playlist", "Friday Night", smart = false)

    @Test
    fun `a playlist with a film or an episode is listed with pictures, one of songs and a collection are not`() {
        assertTrue(isFilmList(ItemDetails(playlist, listOf(film, episode))))
        assertFalse(isFilmList(ItemDetails(playlist, listOf(song))))
        assertFalse(isFilmList(ItemDetails(playlist.copy(type = "collection"), listOf(film))))
        assertFalse("still loading", isFilmList(ItemDetails(playlist)))
        assertEquals("a film by its poster, an episode by its own still", listOf("/poster", "/still"), listOf(film, episode).map(::rowPicture))
    }

    @Test
    fun `under its own name an episode has its show and number, a film its year`() {
        assertEquals(listOf("Silo · S1 · E1", "1995"), listOf(episode, film).map(::rowLine))
        assertEquals("a song says who it is by", "The Oscillators", rowLine(song.copy(grandparentTitle = "The Oscillators")))
    }

    @Test
    fun `a playlist and a collection say how much is in them and how long it takes, once that is known`() {
        val hour = film.copy(duration = 3_600_000)
        assertEquals("2 items · 1h 40m", contentsLine(ItemDetails(playlist, listOf(hour, episode.copy(duration = 2_400_000)))))
        assertEquals("2 songs · 8m", contentsLine(ItemDetails(playlist, listOf(song, song).map { it.copy(duration = 240_000) })))
        assertNull("not here yet", contentsLine(ItemDetails(playlist)))
        assertNull("an album has a heading of its own", contentsLine(ItemDetails(playlist.copy(type = "album"), listOf(song))))
        val collection = playlist.copy(type = "collection")
        assertEquals("1 item · 1h", contentsLine(ItemDetails(collection, listOf(hour))))
        assertEquals("a show gives the length of an episode", "2 items", contentsLine(ItemDetails(collection, listOf(hour, hour.copy(type = "show")))))
    }

    @Test
    fun `only a playlist known not to fill itself can be changed`() {
        assertTrue(canArrange(playlist))
        assertFalse(canArrange(playlist.copy(smart = true)))
        assertFalse(canArrange(playlist.copy(smart = null)))
    }

    @Test
    fun `an entry goes behind another, or to the top`() {
        fun move(what: String, after: String?) = listOf("a", "b", "c", "d").placed({ it == what }, { it == after })
        assertEquals(listOf("b", "c", "a", "d"), move("a", after = "c"))
        assertEquals(listOf("d", "a", "b", "c"), move("d", after = null))
        assertEquals("where it was", listOf("a", "b", "c", "d"), move("b", after = "a"))
        assertEquals("gone meanwhile", listOf("a", "b", "c", "d"), move("x", after = "a"))
    }

    @Test
    fun `a download has its size beside the year or the episode`() {
        val den = VerifiedServer("Den", "den", "https://den", "t", local = true, relay = false)
        assertEquals(listOf("1995 · 1.5 GB"), LocalCopy(den, film, 1536L * 1024 * 1024).lines)
        assertEquals("Freedom Day", LocalCopy(den, episode, 1024).lines.first())
        assertTrue(LocalCopy(den, episode, 1024).lines.last().endsWith(" · 1.0 KB"))
        assertEquals("nothing to add", listOf("1995"), linesWith(film, null))
    }

    @Test
    fun `a failed download says so in short under its poster`() {
        assertEquals("Download failed", shortStatus(DownloadState.Failed(PlexError.Download("1", "The server ran out of space while it converted this."))))
        assertEquals("Downloading, 40%", shortStatus(DownloadState.Running(40, 100)))
    }

    @Test
    fun `a logo gets the shade it shows on`() {
        val box = Color(0xFF232323)
        val light = Color(0xFFF5F5F5)
        val clear = 0
        fun plate(vararg pixels: Long) = plateFor(pixels.map { it.toInt() }.toIntArray() + clear, box, light)
        assertEquals("black on clear", light, plate(0xFF000000, 0xFF0B1F4B))
        assertEquals("white on clear", box, plate(0xFFFFFFFF))
        assertEquals("mostly white with a dark edge", box, plate(0xFFFFFFFF, 0xFFFFFFFF, 0xFF000000))
        assertEquals("a dark logo with a background of its own", box, plateFor(intArrayOf(0xFF000000.toInt()), box, light))
        assertEquals("nothing but clear", box, plateFor(intArrayOf(clear), box, light))
    }
}
