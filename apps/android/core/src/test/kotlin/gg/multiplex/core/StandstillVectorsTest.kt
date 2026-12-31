package gg.multiplex.core

import gg.multiplex.core.syncplay.Standstill
import gg.multiplex.core.syncplay.SyncplayMachine
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/** Every case of `spec/conformance/standstill.vectors.json`: where a room goes once a picture is back after an outage. */
class StandstillVectorsTest {
    @Serializable
    private data class Times(val standsMs: Long, val movedMs: Long)

    @Serializable
    private sealed interface Step {
        val nowMs: Long

        @Serializable
        @SerialName("room")
        data class Room(override val nowMs: Long, val paused: Boolean, val positionMs: Long) : Step

        @Serializable
        @SerialName("seats")
        data class Seats(override val nowMs: Long, val ready: Map<String, Boolean?>) : Step

        @Serializable
        @SerialName("back")
        data class Back(override val nowMs: Long, val goesBackToMs: Long?) : Step
    }

    @Serializable
    private data class Case(val id: String, val steps: List<Step>)

    @Serializable
    private data class Vectors(val times: Times, val standstillVectors: List<Case>)

    private val json = Json {
        ignoreUnknownKeys = true
        classDiscriminator = "kind"
    }
    private val vectors = json.decodeFromString<Vectors>(
        File(System.getProperty("multiplex.standstillVectors") ?: error("multiplex.standstillVectors system property is not set by Gradle")).readText(),
    )

    @Test
    fun `the times are the shared ones`() = assertEquals(vectors.times, Times(Standstill.STANDS_MS, Standstill.MOVED_MS))

    @Test
    fun `every case ends where it says`() {
        assertTrue(vectors.standstillVectors.isNotEmpty())
        for (case in vectors.standstillVectors) {
            var room = SyncplayMachine("alice", commandId = 0, paused = true, positionMs = 0, lastUpdateMs = 0)
            var ready: Collection<Boolean?> = emptyList()
            var now: Standstill = Standstill.Someone
            for (step in case.steps) {
                when (step) {
                    is Step.Back -> {
                        assertEquals("${case.id} at ${step.nowMs}", step.goesBackToMs, now.goesBackTo(step.nowMs))
                        continue
                    }
                    is Step.Room -> room = room.copy(paused = step.paused, positionMs = step.positionMs, lastUpdateMs = step.nowMs)
                    is Step.Seats -> ready = step.ready.values
                }
                now = now.next(ready, room, step.nowMs)
            }
        }
    }
}
