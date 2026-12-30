package gg.multiplex.core

import gg.multiplex.core.account.FriendsClient
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.auth.Session
import gg.multiplex.core.media.MediaCollection
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.RawPlaylist
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexJson
import gg.multiplex.core.net.PlexResult
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.SerializationException
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

/** Real PMS and community.plex.tv send some counts, ids and flags as strings or `0`/`1`. */
class LenientDecodingTest {
    private val identity = ClientIdentity("client-1")
    private val session = Session(PlexUser(1, "uuid-1", "owner", "Owner"), "account-token")

    /** Community friends from a server that answers the GraphQL query with [body]. */
    private suspend fun communityFriends(body: String) = MockWebServer().use { server ->
        server.start()
        server.enqueue(MockResponse.Builder().body(body).build())
        FriendsClient(PlexContext(Endpoints.Emulator(server.url("/").toString()), identity), PlexHttp(OkHttpClient(), identity)).communityFriends(session)
    }

    private fun item(leafCount: String) =
        """{"ratingKey":"1","key":"/library/metadata/1","type":"show","title":"Orbital","leafCount":$leafCount,"viewedLeafCount":3}"""

    private fun collection(childCount: String) =
        """{"ratingKey":"9","key":"/library/collections/9/children","title":"Sci-Fi","childCount":$childCount}"""

    private fun playlist(smart: String, leafCount: String = "2") =
        """{"ratingKey":"8","key":"/playlists/8/items","title":"Mix","playlistType":"audio","smart":$smart,"leafCount":$leafCount}"""

    @Test
    fun `counts decode from numbers and numeric strings, and anything else is still rejected`() {
        listOf("3", "\"3\"").forEach { count ->
            val show = PlexJson.decodeFromString(MediaItem.serializer(), item(count))
            assertEquals(count, 3, show.leafCount)
            assertEquals(count, true, show.isWatched)
            assertEquals(count, 3, PlexJson.decodeFromString(MediaCollection.serializer(), collection(count)).childCount)
            assertEquals(count, 3, PlexJson.decodeFromString(RawPlaylist.serializer(), playlist("false", count)).leafCount)
        }
        assertNull(PlexJson.decodeFromString(MediaItem.serializer(), item("null")).leafCount)
        listOf("\"three\"", "\"\"", "2.5", "true", "[3]").forEach { bad ->
            assertThrows(bad, SerializationException::class.java) { PlexJson.decodeFromString(MediaItem.serializer(), item(bad)) }
            assertThrows(bad, SerializationException::class.java) { PlexJson.decodeFromString(MediaCollection.serializer(), collection(bad)) }
        }
    }

    @Test
    fun `playlist smart decodes from booleans and 0 or 1, and anything else is still rejected`() {
        mapOf("true" to true, "false" to false, "1" to true, "0" to false, "\"1\"" to true, "\"0\"" to false).forEach { (wire, smart) ->
            val decoded = PlexJson.decodeFromString(RawPlaylist.serializer(), playlist(wire)).toPlaylist()
            assertEquals(wire, smart, decoded?.smart)
        }
        listOf("2", "\"true\"", "\"yes\"", "null", "{}").forEach { bad ->
            assertThrows(bad, SerializationException::class.java) { PlexJson.decodeFromString(RawPlaylist.serializer(), playlist(bad)) }
        }
    }

    @Test
    fun `community friends decode a string idRaw and still skip entries without one`() = runTest {
        val friends = communityFriends(
            """{"data":{"allFriendsV2":[
            {"user":{"id":"friend-81","idRaw":"81","username":"samjo","displayName":"Sam and Jo"}},
            {"user":{"id":"friend-83","idRaw":83,"username":"jordan","displayName":"Jordan"}},
            {"user":{"id":"no-raw","username":"ghost"}}]}}""",
        )
        assertEquals(listOf(81L, 83L), (friends as? PlexResult.Ok)?.value?.map { it.id })
    }

    @Test
    fun `a non-numeric community idRaw costs that friend alone, and is no guessed id`() = runTest {
        val friends = communityFriends("""{"data":{"allFriendsV2":[{"user":{"idRaw":"friend-81"}},{"user":{"idRaw":83}}]}}""")
        assertEquals(listOf(83L), (friends as? PlexResult.Ok)?.value?.map { it.id })
    }
}
