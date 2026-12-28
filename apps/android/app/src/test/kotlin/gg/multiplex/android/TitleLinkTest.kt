package gg.multiplex.android

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaCollection
import gg.multiplex.core.media.MediaItem
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class TitleLinkTest {
    private val den = VerifiedServer("Den", "den-1", "https://den.example", "token", local = true, relay = false, owned = true)

    @Test
    fun `a title and a collection are shared with their server, and read back`() {
        val show = MediaItem(ratingKey = "42", key = "/library/metadata/42", type = "show", title = "Orbital")
        assertEquals("https://multiplex.gg/item/42?server=den-1", TitleLink.of(den, show))
        assertEquals(TitleLink.Item("42", "den-1"), TitleLink.parse(TitleLink.of(den, show)))

        val collection = MediaCollection("901", "/library/collections/901/children", "Cats & Dogs: 50% more").asItem()
        val link = TitleLink.of(den, collection)
        assertEquals("https://multiplex.gg/collection/901?title=Cats%20%26%20Dogs%3A%2050%25%20more&server=den-1", link)
        assertEquals(TitleLink.Collection("901", "den-1", "Cats & Dogs: 50% more"), TitleLink.parse(link))
    }

    @Test
    fun `links without a server keep working`() {
        assertEquals(TitleLink.Item("42", null), TitleLink.parse("https://multiplex.gg/item/42"))
        assertEquals(TitleLink.Collection("901", null, "Collection"), TitleLink.parse("https://multiplex.gg/collection/901"))
    }

    @Test
    fun `a watch link plays a title when it names a server, and joins a room when it does not`() {
        val title = "https://multiplex.gg/watch/42?server=den-1"
        assertEquals(TitleLink.Watch("42", "den-1"), TitleLink.parse(title))
        assertNull(RoomDeepLink.parse(title))
        assertNull("a damaged server makes it no room", RoomDeepLink.parse("https://multiplex.gg/watch/42?server="))
        for (id in listOf("5f0c-room", "42")) {
            val room = "https://multiplex.gg/watch/$id"
            assertNull(TitleLink.parse(room))
            assertEquals(id, RoomDeepLink.parse(room))
        }
    }

    @Test
    fun `anything else is no title link, and a damaged server is not left out`() {
        listOf(
            null,
            "",
            "https://multiplex.gg/item/",
            "https://multiplex.gg/item/42/extra",
            "https://multiplex.gg/item/4%2F2",
            "https://multiplex.gg/item/42?server=",
            "https://multiplex.gg/item/42?server=a/b",
            "https://multiplex.gg/item/42?server=%zz",
            "http://multiplex.gg/item/42",
            "https://multiplex.gg:8443/item/42",
            "https://multiplex.gg.evil.example/item/42",
            "https://evil.example/item/42?server=den-1",
            "https://multiplex.gg/room/42",
        ).forEach { assertNull(it, TitleLink.parse(it)) }
    }
}
