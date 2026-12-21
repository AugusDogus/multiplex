package gg.multiplex.core

import gg.multiplex.core.account.PinnedSource
import gg.multiplex.core.account.PlexSidebarPinsClient
import gg.multiplex.core.account.SidebarPins
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.auth.Session
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Section
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.buildJsonArray
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.put
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import mockwebserver3.RecordedRequest
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class SidebarPinsTest {
    private val identity = ClientIdentity("client-1")
    private val session = Session(PlexUser(1, "uuid-1", "owner", "Owner"), "owner-token")
    private val den = VerifiedServer("Den", "machine-den", "https://lan.plex.direct:32400", "secret", local = true, relay = false, owned = true)

    private fun <T> ok(result: PlexResult<T>): T = when (result) {
        is PlexResult.Ok -> result.value
        is PlexResult.Err -> throw AssertionError("expected Ok, got ${result.error}")
    }

    /** A pin as Plex Web stores it on `clients.plex.tv`. */
    private fun pin(directory: String, type: String, title: String) = buildJsonObject {
        put("key", "source--$type--machine-den--com.plexapp.plugins.library--$directory")
        put("sourceType", type)
        put("machineIdentifier", "machine-den")
        put("providerIdentifier", PinnedSource.LIBRARY_PROVIDER)
        put("directoryID", directory)
        put("title", title)
        put("serverFriendlyName", "Den")
        put("isFullOwnedServer", true)
        put("futureField", "kept")
    }

    /** Plex's real `experience` layout: pins plus keys Multiplex never models. */
    private val experience = buildJsonObject {
        put(
            "sidebarSettings",
            buildJsonObject {
                put("hasCompletedSetup", false)
                put("collapsed", true)
                put(
                    "pinnedSources",
                    buildJsonArray {
                        add(pin("7", "tv", "Anime"))
                        add(pin("1", "movies", "Movies"))
                        add(buildJsonObject { put("title", "Unreadable") })
                        add(pin("2", "tv", "TV Shows"))
                    },
                )
            },
        )
        put("homeSettings", buildJsonObject { put("hubs", buildJsonArray { add(JsonPrimitive("continue")) }) })
        put("recentSearches", buildJsonArray { add(buildJsonObject { put("query", "orbital") }) })
    }

    private fun userBody(experience: JsonObject) = buildJsonObject {
        put("id", 1)
        put(
            "settings",
            buildJsonArray {
                add(buildJsonObject { put("id", "language"); put("type", "string"); put("value", "en"); put("hidden", false) })
                add(buildJsonObject { put("id", "experience"); put("type", "json"); put("value", experience.toString()); put("hidden", true) })
            },
        )
    }.toString()

    private fun json(body: String) = MockResponse.Builder().body(body).build()

    private fun client(server: MockWebServer) =
        PlexSidebarPinsClient(PlexContext(Endpoints.Emulator(server.url("/").toString()), identity), PlexHttp(OkHttpClient(), identity))

    /** The `experience` JSON a settings POST wrote. */
    private fun written(request: RecordedRequest): JsonObject {
        val envelope = Json.parseToJsonElement(request.body?.utf8().orEmpty()).jsonObject
        val settings = Json.parseToJsonElement(envelope.getValue("value").jsonPrimitive.content).jsonArray
        val entry = settings.single().jsonObject
        assertEquals("experience", entry.getValue("id").jsonPrimitive.content)
        assertEquals("json", entry.getValue("type").jsonPrimitive.content)
        assertEquals(JsonPrimitive(true), entry["hidden"])
        return Json.parseToJsonElement(entry.getValue("value").jsonPrimitive.content).jsonObject
    }

    private fun JsonObject.sidebar(): JsonObject = getValue("sidebarSettings").jsonObject
    private fun JsonObject.directories(): List<String> =
        sidebar().getValue("pinnedSources").jsonArray.map { it.jsonObject["directoryID"]?.jsonPrimitive?.content ?: "?" }

    @Test
    fun `live pins come from clients plex tv and the emulator serves them on its own origin`() {
        assertEquals("https://clients.plex.tv", Endpoints.Live.clients)
        assertEquals("http://127.0.0.1:32401", Endpoints.Emulator("http://127.0.0.1:32401/").clients)
    }

    @Test
    fun `reading pins parses the experience setting in exact pin order, one entry per show library`() = runTest {
        MockWebServer().use { plex ->
            plex.start()
            plex.enqueue(json(userBody(experience)))
            val pins = ok(client(plex).read(session))
            assertEquals(listOf("Anime", "Movies", "TV Shows"), pins.pinned.map { it.title })
            assertEquals(listOf("tv", "movies", "tv"), pins.pinned.map { it.sourceType })
            assertEquals(PinnedSource.Identity("machine-den", PinnedSource.LIBRARY_PROVIDER, "7"), pins.pinned.first().identity)
            assertEquals(JsonPrimitive("kept"), pins.pinned.first().raw["futureField"])
            assertEquals(1, pins.indexOf(PinnedSource.Identity("machine-den", PinnedSource.LIBRARY_PROVIDER, "1")))

            val request = plex.takeRequest()
            assertEquals("GET", request.method)
            assertEquals("/api/v2/user", request.url.encodedPath)
            listOf("includeSubscriptions", "includeProviders", "includeSettings", "includeSharedSettings").forEach {
                assertEquals(it, "1", request.url.queryParameter(it))
            }
            assertEquals("owner-token", request.headers["X-Plex-Token"])
            assertEquals("Plex Web", request.headers["X-Plex-Product"])
            assertEquals("client-1", request.headers["X-Plex-Client-Identifier"])
            assertEquals("application/json", request.headers["Accept"])
        }
    }

    @Test
    fun `an account without an experience setting has no pins, and a corrupt one is an error`() = runTest {
        MockWebServer().use { plex ->
            plex.start()
            plex.enqueue(json("""{"settings":[{"id":"language","type":"string","value":"en"}]}"""))
            plex.enqueue(json("""{"settings":[{"id":"experience","type":"json","value":"{not json"}]}"""))
            assertEquals(emptyList<PinnedSource>(), ok(client(plex).read(session)).pinned)
            val corrupt = client(plex).read(session)
            assertTrue((corrupt as? PlexResult.Err)?.error is PlexError.Decode)
        }
    }

    /** `/api/v2/user` bodies whose `experience` Multiplex cannot read exactly, so a pin would overwrite it. */
    private val unreadableBodies = mapOf(
        "no settings" to """{"id":1}""",
        "settings not an array" to """{"settings":{"id":"experience"}}""",
        "settings entry not an object" to """{"settings":["experience"]}""",
        "experience typed as a string" to """{"settings":[{"id":"experience","type":"string","value":"{}"}]}""",
        "experience without a type" to """{"settings":[{"id":"experience","value":"{}"}]}""",
        "experience without a value" to """{"settings":[{"id":"experience","type":"json"}]}""",
        "experience value not a string" to """{"settings":[{"id":"experience","type":"json","value":{"sidebarSettings":{}}}]}""",
        "experience value a JSON array" to """{"settings":[{"id":"experience","type":"json","value":"[]"}]}""",
        "sidebarSettings not an object" to """{"settings":[{"id":"experience","type":"json","value":"{\"sidebarSettings\":[]}"}]}""",
        "sidebarSettings null" to """{"settings":[{"id":"experience","type":"json","value":"{\"sidebarSettings\":null}"}]}""",
        "pinnedSources not an array" to
            """{"settings":[{"id":"experience","type":"json","value":"{\"sidebarSettings\":{\"pinnedSources\":{}}}"}]}""",
    )

    @Test
    fun `an experience setting Multiplex cannot read exactly fails closed and is never overwritten`() = runTest {
        val photos = PinnedSource.of(den, Section("9", "photo", "Photos"))
        unreadableBodies.forEach { (case, body) ->
            MockWebServer().use { plex ->
                plex.start()
                plex.enqueue(json(body))
                plex.enqueue(json(body))
                assertTrue(case, (client(plex).read(session) as? PlexResult.Err)?.error is PlexError.Decode)
                val write = client(plex).setPinned(session, photos, pinned = true)
                assertTrue(case, (write as? PlexResult.Err)?.error is PlexError.Decode)
                assertEquals(case, 2, plex.requestCount)
                assertTrue(case, (1..2).all { plex.takeRequest().method == "GET" })
            }
        }
    }

    @Test
    fun `an experience without sidebar settings or pins is readable and pinning adds them`() {
        val bare = SidebarPins.parse(buildJsonObject { put("homeSettings", buildJsonObject {}) })
        val tv = PinnedSource.of(den, Section("2", "show", "TV Shows"))
        assertEquals(listOf(tv.identity), bare?.pin(tv)?.pinned?.map { it.identity })
        val noPins = SidebarPins.parse(buildJsonObject { put("sidebarSettings", buildJsonObject { put("collapsed", true) }) })
        assertEquals(emptyList<PinnedSource>(), noPins?.pinned)
    }

    @Test
    fun `pinning re-reads, appends and keeps every unknown experience key`() = runTest {
        MockWebServer().use { plex ->
            plex.start()
            plex.enqueue(json(userBody(experience)))
            plex.enqueue(json("""{"settings":[]}"""))
            val photos = PinnedSource.of(den, Section("9", "photo", "Photos"))
            val saved = ok(client(plex).setPinned(session, photos, pinned = true))
            assertEquals(listOf("Anime", "Movies", "TV Shows", "Photos"), saved.pinned.map { it.title })

            assertEquals("/api/v2/user", plex.takeRequest().url.encodedPath)
            val post = plex.takeRequest()
            assertEquals("POST", post.method)
            assertEquals("/api/v2/user/settings", post.url.encodedPath)
            assertEquals("1", post.url.queryParameter("sharedSettings"))
            assertEquals("owner-token", post.headers["X-Plex-Token"])
            assertEquals("Plex Web", post.headers["X-Plex-Product"])
            assertTrue(post.headers["Content-Type"].orEmpty().startsWith("application/json"))
            assertFalse(post.headers["X-Plex-Session-Identifier"].isNullOrBlank())

            val stored = written(post)
            assertEquals(listOf("7", "1", "?", "2", "9"), stored.directories())
            assertEquals(experience["homeSettings"], stored["homeSettings"])
            assertEquals(experience["recentSearches"], stored["recentSearches"])
            assertEquals(JsonPrimitive(true), stored.sidebar()["collapsed"])
            // An explicit hasCompletedSetup is never overwritten.
            assertEquals(JsonPrimitive(false), stored.sidebar()["hasCompletedSetup"])
            val appended = stored.sidebar().getValue("pinnedSources").jsonArray.last().jsonObject
            assertEquals(JsonPrimitive("source--photo--machine-den--com.plexapp.plugins.library--9"), appended["key"])
            assertEquals(JsonPrimitive("photo"), appended["sourceType"])
            assertEquals(JsonPrimitive("Den"), appended["serverFriendlyName"])
            assertEquals(JsonPrimitive(true), appended["isFullOwnedServer"])
        }
    }

    @Test
    fun `unpinning removes only the matching identity and round-trips through a later read`() = runTest {
        MockWebServer().use { plex ->
            plex.start()
            plex.enqueue(json(userBody(experience)))
            plex.enqueue(json("""{"settings":[]}"""))
            val movies = PinnedSource.of(den, Section("1", "movie", "Movies"))
            val saved = ok(client(plex).setPinned(session, movies, pinned = false))
            assertEquals(listOf("Anime", "TV Shows"), saved.pinned.map { it.title })
            plex.takeRequest()
            val stored = written(plex.takeRequest())
            assertEquals(listOf("7", "?", "2"), stored.directories())
            assertEquals(experience["recentSearches"], stored["recentSearches"])

            plex.enqueue(json(userBody(stored)))
            assertEquals(saved.pinned, ok(client(plex).read(session)).pinned)
        }
    }

    @Test
    fun `new pins use Plex Web's live source type and key shape`() {
        val expected = mapOf("movie" to "movies", "show" to "tv", "artist" to "music", "photo" to "photo", "livetv" to "livetv")
        expected.forEach { (sectionType, sourceType) ->
            val source = PinnedSource.of(den, Section("4", sectionType, "Library"))
            val key = "source--$sourceType--machine-den--com.plexapp.plugins.library--4"
            assertEquals(sourceType, source.sourceType)
            assertEquals(key, source.key)
            assertEquals(JsonPrimitive(sourceType), source.raw["sourceType"])
            assertEquals(JsonPrimitive(key), source.raw["key"])
        }
        // A pin stored with another key and source type for the same library is still the same pin.
        val legacy = buildJsonObject {
            put("key", "/library/sections/2/all")
            put("sourceType", "show")
            put("machineIdentifier", "machine-den")
            put("providerIdentifier", PinnedSource.LIBRARY_PROVIDER)
            put("directoryID", "2")
        }
        val stored = buildJsonObject { put("sidebarSettings", buildJsonObject { put("pinnedSources", buildJsonArray { add(legacy) }) }) }
        val pins = SidebarPins.parse(stored) ?: throw AssertionError("a well-formed experience is readable")
        val tv = PinnedSource.of(den, Section("2", "show", "TV Shows"))
        assertTrue(pins.isPinned(tv.identity))
        assertEquals(pins, pins.pin(tv))
        assertEquals(emptyList<PinnedSource>(), pins.unpin(tv.identity).pinned)
    }

    @Test
    fun `a first pin completes sidebar setup, and pin and unpin are idempotent`() {
        val tv = PinnedSource.of(den, Section("2", "show", "TV Shows"))
        val first = SidebarPins.Empty.pin(tv)
        assertEquals(JsonPrimitive(true), first.experience.getValue("sidebarSettings").jsonObject["hasCompletedSetup"])
        assertEquals(first, first.pin(tv))
        assertEquals(emptyList<PinnedSource>(), first.unpin(tv.identity).pinned)
        assertEquals(first.unpin(tv.identity), first.unpin(tv.identity).unpin(tv.identity))
        // Another server's section with the same key is a different pin.
        val other = PinnedSource.of(den.copy(machineIdentifier = "machine-cabin"), Section("2", "show", "TV Shows"))
        assertEquals(listOf(tv.identity, other.identity), first.pin(other).pinned.map { it.identity })
    }

    @Test
    fun `a failed save is a value and reports the operation`() = runTest {
        MockWebServer().use { plex ->
            plex.start()
            plex.enqueue(json(userBody(experience)))
            plex.enqueue(MockResponse.Builder().code(500).build())
            val result = client(plex).setPinned(session, PinnedSource.of(den, Section("9", "photo", "Photos")), pinned = true)
            val error = (result as? PlexResult.Err)?.error
            assertTrue(error is PlexError.Http && error.status == 500 && error.operation == "Pin Photos")
        }
    }
}
