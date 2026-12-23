package gg.multiplex.core.syncplay

import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.doubleOrNull

/** Network delay to the SyncPlay server, measured from the pings both sides stamp. */
data class Latency(
    /** The last round trip; the server needs it to judge its own delay. */
    val roundTripMs: Double = 0.0,
    val averageMs: Double = 0.0,
    /** How old a frame is by the time it arrives. */
    val forwardMs: Double = 0.0,
) {
    /** SyncPlay's own estimate: half the average round trip, plus any extra the server does not see. */
    fun measure(ping: JsonObject?, nowMs: Long): Latency {
        val sent = ping.seconds("clientLatencyCalculation")?.takeIf { it > 0 } ?: return this
        val server = ping.seconds("serverRtt") ?: return this
        val roundTrip = nowMs - sent * MS
        if (roundTrip < 0 || roundTrip > MAX_ROUND_TRIP_MS) return this
        val average = if (averageMs == 0.0) roundTrip else averageMs * AVERAGE_WEIGHT + roundTrip * (1 - AVERAGE_WEIGHT)
        return Latency(roundTrip, average, average / 2 + maxOf(0.0, roundTrip - server * MS))
    }

    /** The server's ping to echo, with our round trip once there is one. */
    fun answer(ping: JsonObject?): JsonObject? =
        if (roundTripMs == 0.0) ping else JsonObject(ping.orEmpty() + ("clientRtt" to JsonPrimitive(roundTripMs / MS)))

    private companion object {
        const val MS = 1_000.0
        const val AVERAGE_WEIGHT = 0.85

        /** A longer round trip is a clock change or a stale stamp, not a network. */
        const val MAX_ROUND_TRIP_MS = 60_000

        fun JsonObject?.seconds(key: String): Double? = (this?.get(key) as? JsonPrimitive)?.doubleOrNull?.takeIf { it >= 0 }
    }
}
