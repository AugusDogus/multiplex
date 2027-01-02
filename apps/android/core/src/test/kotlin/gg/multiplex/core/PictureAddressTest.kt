package gg.multiplex.core

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.PictureAddress
import okhttp3.HttpUrl.Companion.toHttpUrl
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNull
import org.junit.Test

class PictureAddressTest {
    private val haus = VerifiedServer("Haus", "haus", "https://192-168-1-2.x.plex.direct:32400", "secret", local = true, relay = false)

    private fun VerifiedServer.poster(path: String = "/library/metadata/1/thumb/9", width: Float = 200f) =
        checkNotNull(PictureAddress.parse(checkNotNull(LibraryClient.imageUrl(this, path, width, width * 1.5f))))

    @Test
    fun `a poster is found again wherever its server is, and without a token`() {
        val now = haus.poster()
        assertEquals(now.key, haus.copy(uri = "https://1-2-3-4.x.plex.direct:32400", accessToken = "").poster().key)
        assertFalse(now.key.contains("secret") || now.key.contains("Token"))
        assertFalse(haus.copy(accessToken = "").poster().canBeAsked)
    }

    @Test
    fun `another picture, size or server is another one`() {
        val now = haus.poster()
        val others = listOf(haus.poster("/library/metadata/2/thumb/9"), haus.poster(width = 400f), haus.copy(machineIdentifier = "cabin").poster())
        others.forEach { assertNotEquals(now.key, it.key) }
        assertEquals("the same poster, larger", now.picture, others[1].picture)
        assertEquals(others[1].key, now.keyAt(400, 600))
        assertNotEquals("the same number elsewhere", now.picture, others[2].picture)
        assertNull(PictureAddress.parse("https://plex.tv/users/1/avatar"))
        assertEquals(others[1].key, PictureAddress.parse(now.resized(400f, 600f))?.key)
    }

    @Test
    fun `a mosaic is blurred behind a page, and stays sharp as a cover`() {
        fun blur(address: String?) = checkNotNull(address).toHttpUrl().queryParameter("blur")
        val mosaics = listOf("/playlists/12/composite/9", "/library/sections/1/composite/9")
        mosaics.forEach {
            assertEquals("100", blur(LibraryClient.backdropUrl(haus, it, 800f, 450f)))
            assertNull(blur(LibraryClient.imageUrl(haus, it, 800f, 450f)))
        }
        assertNull("a picture of a film's own", blur(LibraryClient.backdropUrl(haus, "/library/metadata/1/art/9", 800f, 450f)))
        assertNotEquals(
            "one never stands in for the other",
            PictureAddress.parse(checkNotNull(LibraryClient.backdropUrl(haus, mosaics[0], 800f, 450f)))?.picture,
            PictureAddress.parse(checkNotNull(LibraryClient.imageUrl(haus, mosaics[0], 800f, 450f)))?.picture,
        )
    }

    @Test
    fun `a picture that is itself asked for in a size keeps its own address inside ours`() {
        val category = "/photo/:/transcode?blendColor=2B717E&width=2560&height=1440&url=%2Flibrary%2Fmetadata%2F41%2Fart%2F1700000000"
        listOf(LibraryClient.imageUrl(haus, category, 320f, 180f), LibraryClient.backdropUrl(haus, category, 320f, 180f)).forEach { address ->
            val url = checkNotNull(address).toHttpUrl()
            assertEquals("whole, and as it came", listOf(category), url.queryParameterValues("url"))
            assertEquals("only our size counts", listOf("320") to listOf("180"), url.queryParameterValues("width") to url.queryParameterValues("height"))
            assertNull(url.queryParameter("blendColor"))
            val picture = checkNotNull(PictureAddress.parse(address))
            assertEquals(320 to 180, picture.width to picture.height)
            val larger = picture.resized(640f, 360f)
            assertEquals(category, larger.toHttpUrl().queryParameter("url"))
            assertEquals("the same picture, larger", picture.picture, PictureAddress.parse(larger)?.picture)
        }
        assertNotEquals("another color is another picture", haus.poster(category).picture, haus.poster(category.replace("2B717E", "7E2B3A")).picture)
    }
}
