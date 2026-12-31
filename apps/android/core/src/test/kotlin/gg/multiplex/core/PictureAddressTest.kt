package gg.multiplex.core

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.PictureAddress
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
}
