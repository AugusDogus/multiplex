package gg.multiplex.core

import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.syncplay.SyncPlayOptions
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.syncplay.SyncPlaySocket
import gg.multiplex.core.syncplay.SyncPlayTransport
import gg.multiplex.core.together.Room
import gg.multiplex.core.together.RoomHere
import gg.multiplex.core.together.RoomInput
import gg.multiplex.core.together.RoomService
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class RoomHereTest {
    private val asked = mutableListOf<String>()
    private val offline = PlexError.Network("Watch Together", "https://together.plex.tv", "offline", "Watch Together did not answer.")

    private inner class Rooms(private val made: PlexResult<Room>) : RoomService {
        override val userId = 1L
        override suspend fun create(input: RoomInput) = made.also { asked += "create ${input.title} for ${input.users}" }
        override suspend fun leave(id: String) = PlexResult.ok(Unit).also { asked += "leave $id" }
        override suspend fun list() = throw AssertionError("nobody asked")
        override suspend fun get(id: String) = throw AssertionError("nobody asked")
        override suspend fun friends() = throw AssertionError("nobody asked")
    }

    /** A room that welcomes everybody, or hangs up on them. */
    private fun seat(welcomes: Boolean) = SyncPlaySession(
        SyncPlayOptions(url = "ws://127.0.0.1/syncplay", token = null, room = "r1", username = "me"),
        SyncPlayTransport { _, listener ->
            object : SyncPlaySocket {
                override fun send(text: String): Boolean {
                    asked += text.take(TOLD)
                    return true
                }

                override fun close(code: Int, reason: String) {
                    asked += "hang up"
                }
            }.also {
                if (welcomes) {
                    listener.onMessage("""{"Hello":{"version":"1.6.4","username":"me","room":{"name":"r1"}}}""")
                    listener.onMessage("""{"State":{"commandId":0,"playstate":{"paused":true,"position":0.0,"setBy":null}}}""")
                } else {
                    listener.onClosed(1001, "not today")
                }
            }
        },
    )

    private suspend fun open(place: RoomHere.Place?, made: PlexResult<Room> = PlexResult.ok(Room("r1", "Heat")), welcomes: Boolean = true) =
        RoomHere(Rooms(made)).open(RoomInput("Heat", "server://pms/library/metadata/1", listOf(2, 3)), seat = { PlexResult.ok(seat(welcomes)) }, place = { place })

    @Test
    fun `the room hears where the player is, playing or paused`() = runTest {
        for (paused in listOf(false, true)) {
            asked.clear()
            val opened = (open(RoomHere.Place(paused, 300_000)) as PlexResult.Ok).value ?: throw AssertionError("no room")
            val machine = opened.session.state.value.machine
            assertEquals(paused to 300_000L, machine.paused to machine.positionMs)
            assertTrue(opened.session.hasAuthoritativeState)
            assertEquals("create Heat for [2, 3]", asked.first())
            assertTrue("$asked", asked.none { it.startsWith("leave") })
        }
    }

    @Test
    fun `no room is left behind by one that failed or that nobody is there for`() = runTest {
        assertEquals(offline, (open(RoomHere.Place(false, 1), made = PlexResult.err(offline)) as PlexResult.Err).error)
        assertEquals(listOf("create Heat for [2, 3]"), asked)
        asked.clear()
        assertTrue(open(RoomHere.Place(false, 1), welcomes = false) is PlexResult.Err)
        assertEquals("leave r1", asked.last())
        asked.clear()
        assertNull("the viewer has closed the player", (open(place = null) as PlexResult.Ok).value)
        assertEquals("leave r1", asked.last())
    }

    private companion object {
        const val TOLD = 60
    }
}
