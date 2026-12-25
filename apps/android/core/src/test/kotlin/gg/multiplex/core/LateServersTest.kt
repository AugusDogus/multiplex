package gg.multiplex.core

import gg.multiplex.core.discovery.Discovery
import gg.multiplex.core.discovery.ServerSurvey
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import kotlinx.coroutines.runBlocking
import okhttp3.Interceptor
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Protocol
import okhttp3.Response
import okhttp3.ResponseBody.Companion.toResponseBody
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.IOException
import kotlin.time.measureTimedValue

/** One server that is off must not hold up opening the ones that are on. */
class LateServersTest {
    /** A server answering its probe after [afterMs], or failing it then when not [up]. */
    private data class Pms(val id: String, val afterMs: Long, val up: Boolean = true, val owned: Boolean = false)

    private fun survey(vararg servers: Pms, preferred: String? = null, hurry: Boolean = true): Pair<ServerSurvey, Long> = runBlocking {
        val network = Interceptor { chain ->
            val url = chain.request().url
            val body = if (url.encodedPath == "/api/v2/resources") {
                servers.joinToString(",", "[", "]") {
                    """{"name":"${it.id}","product":"Plex Media Server","provides":"server","clientIdentifier":"${it.id}","owned":${it.owned},"connections":[
                        {"protocol":"https","address":"a","port":32400,"uri":"https://${it.id}:32400","local":false,"relay":false}]}"""
                }
            } else {
                val pms = servers.single { it.id == url.host }
                val until = System.nanoTime() + pms.afterMs * 1_000_000
                while (System.nanoTime() < until && !chain.call().isCanceled()) Thread.sleep(2)
                if (!pms.up || chain.call().isCanceled()) throw IOException("timeout")
                """{"MediaContainer":{"machineIdentifier":"${pms.id}"}}"""
            }
            Response.Builder().request(chain.request()).protocol(Protocol.HTTP_1_1).code(200).message("OK").body(body.toResponseBody("application/json".toMediaType())).build()
        }
        val context = PlexContext(Endpoints.Live, ClientIdentity("c"))
        val discovery = Discovery(context, PlexHttp(OkHttpClient.Builder().addInterceptor(network).build(), context.identity))
        val (result, took) = measureTimedValue { discovery.survey("token", preferred, hurry) }
        (result as PlexResult.Ok).value to took.inWholeMilliseconds
    }

    private fun ids(survey: ServerSurvey) = survey.verified.map { it.machineIdentifier }

    @Test
    fun `a dead shared server no longer holds up your own`() {
        val (survey, took) = survey(Pms("friend", DEAD_MS, up = false), Pms("mine", 20, owned = true))
        assertEquals(listOf("mine"), ids(survey))
        assertEquals(listOf("friend" to true), survey.unreachable.map { it.resource.clientIdentifier to it.late })
        assertTrue("took $took ms", took < 2_500)
    }

    @Test
    fun `everything that answers in time is there, without waiting further`() {
        val (survey, took) = survey(Pms("friend", 200), Pms("mine", 20, owned = true))
        assertEquals(listOf("mine", "friend"), ids(survey))
        assertTrue(survey.unreachable.isEmpty())
        assertTrue("took $took ms", took < 900)
    }

    @Test
    fun `a slow preferred server is waited for, however fast the others are`() {
        val (survey, _) = survey(Pms("mine", 20, owned = true), Pms("friend", 1_600), preferred = "friend")
        assertEquals(listOf("mine", "friend"), ids(survey))
    }

    @Test
    fun `your own slow server is waited for before a shared one opens`() {
        val (survey, _) = survey(Pms("friend", 20), Pms("mine", 1_600, owned = true))
        assertEquals(listOf("mine", "friend"), ids(survey))
    }

    @Test
    fun `a server that failed is not late`() {
        val (survey, _) = survey(Pms("friend", 50, up = false), Pms("mine", 20, owned = true))
        assertEquals(listOf(false), survey.unreachable.map { it.late })
    }

    @Test
    fun `without hurry every server is waited for`() {
        val (survey, took) = survey(Pms("friend", 1_600), Pms("mine", 20, owned = true), hurry = false)
        assertEquals(listOf("mine", "friend"), ids(survey))
        assertTrue("took $took ms", took >= 1_600)
    }

    private companion object {
        /** `/identity` gives up on a dead address after this long. */
        const val DEAD_MS = 4_000L
    }
}
