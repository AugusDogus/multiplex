package gg.multiplex.core

import gg.multiplex.core.account.SidebarPins
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.KeptAnswers
import gg.multiplex.core.reach.LastVisit
import gg.multiplex.core.reach.LastVisits
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.StandardTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

@OptIn(ExperimentalCoroutinesApi::class)
class LastVisitsTest {
    @get:Rule
    val folder = TemporaryFolder()

    private val haus = VerifiedServer("Haus", "haus", "https://haus", "server-secret", local = true, relay = false, owned = true)
    private val cabin = haus.copy(name = "Cabin", machineIdentifier = "cabin", accessToken = "other-secret")
    private val anna = PlexUser(1, "anna", "anna", "Anna", email = "anna@example.com")

    @Test
    fun `the next start knows who was here and on which servers, but holds no token`() = runTest {
        val visits = LastVisits(KeptAnswers(folder.root, CoroutineScope(coroutineContext), io = StandardTestDispatcher(testScheduler)))
        visits.save(LastVisit(anna, haus, listOf(haus, cabin), SidebarPins.Empty), token = "account-secret")
        advanceUntilIdle()
        val visit = checkNotNull(visits.read("anna", preferred = null))
        assertEquals("Anna" to haus.copy(accessToken = ""), visit.user.title to visit.server)
        assertEquals(listOf("Haus", "Cabin"), visit.servers.map { it.name })
        assertEquals("the one chosen since", "Cabin", visits.read("anna", preferred = "cabin")?.server?.name)
        assertNull(visits.read("ben", preferred = null))

        val file = folder.root.walk().single { it.isFile }
        assertFalse(file.readText().contains("secret") || file.readText().contains("example.com"))
        file.writeText("""{"user":{}}""")
        assertNull(visits.read("anna", preferred = null))
        advanceUntilIdle()
        assertFalse("what cannot be read goes", file.exists())
    }
}
