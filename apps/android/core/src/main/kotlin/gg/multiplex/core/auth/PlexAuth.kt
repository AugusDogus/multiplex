package gg.multiplex.core.auth

import gg.multiplex.core.net.HttpMethod
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.map
import gg.multiplex.core.net.resolveUrl
import kotlinx.coroutines.delay
import kotlinx.serialization.Serializable
import java.time.Instant
import java.time.format.DateTimeParseException

/** `plex.tv/api/v2/pins` linking session. The short [code] is what users type at plex.tv/link. */
@Serializable
data class Pin(
    val id: Long,
    val code: String,
    val authToken: String? = null,
    val expiresAt: String? = null,
) {
    fun status(nowMs: Long): PinStatus {
        val token = authToken
        if (!token.isNullOrEmpty()) return PinStatus.Linked(token)
        val expiry = expiresAt?.let(::parseInstantMs)
        return if (expiry != null && expiry <= nowMs) PinStatus.Expired else PinStatus.Pending(code)
    }
}

private fun parseInstantMs(value: String): Long? = try {
    Instant.parse(value).toEpochMilli()
} catch (_: DateTimeParseException) {
    null
}

/** Lifecycle of a PIN link flow; derived, never stored. */
sealed interface PinStatus {
    data class Pending(val code: String) : PinStatus
    data class Linked(val token: String) : PinStatus
    data object Expired : PinStatus
}

@Serializable
data class PlexUser(
    val id: Long,
    val uuid: String,
    val username: String,
    val title: String,
    val thumb: String? = null,
    val email: String? = null,
    val subscription: Subscription? = null,
    /** Plex's own wording for the plan, such as `Lifetime Plex Pass`. */
    val subscriptionDescription: String? = null,
) {
    val hasPlexPass: Boolean get() = subscription?.active == true

    /** The Plex Pass line in the account drawer. */
    val plexPassLabel: String get() = if (hasPlexPass) subscriptionDescription?.takeIf(String::isNotBlank) ?: "Plex Pass" else "Get Plex Pass"
}

/** The account's Plex Pass, from `GET /api/v2/user`. */
@Serializable
data class Subscription(val active: Boolean = false)

/** A signed-in account: the token stays next to the identity that obtained it. */
data class Session(val user: PlexUser, val token: String)

/** Client-direct PIN auth against `plex.tv`; no Multiplex backend is involved. */
class PlexAuth(
    private val context: PlexContext,
    private val http: PlexHttp,
    private val clock: () -> Long = System::currentTimeMillis,
) {
    suspend fun createPin(): PlexResult<Pin> =
        resolveUrl("Create Plex PIN", context.endpoints.plexTv, "/api/v2/pins?strong=false").flatMap { url ->
            http.json("Create Plex PIN", url, Pin.serializer(), method = HttpMethod.POST)
        }

    suspend fun checkPin(pinId: Long): PlexResult<Pin> =
        resolveUrl("Check Plex PIN", context.endpoints.plexTv, "/api/v2/pins/$pinId").flatMap { url ->
            http.json("Check Plex PIN", url, Pin.serializer())
        }

    /**
     * Poll until the PIN is linked, expires, or [timeoutMs] passes. The user is in a browser
     * meanwhile, where a phone may lose the network for a moment, so a check that does not reach
     * plex.tv is tried again; the code may already be linked.
     */
    suspend fun waitForToken(pinId: Long, intervalMs: Long, timeoutMs: Long): PlexResult<String> {
        val deadline = clock() + timeoutMs
        while (true) {
            val pin = when (val checked = checkPin(pinId)) {
                is PlexResult.Err -> {
                    if (checked.error !is PlexError.Network || clock() >= deadline) return checked
                    delay(intervalMs)
                    continue
                }
                is PlexResult.Ok -> checked.value
            }
            val status = pin.status(clock())
            when {
                status is PinStatus.Linked -> return PlexResult.ok(status.token)
                status is PinStatus.Expired || clock() >= deadline -> return PlexResult.err(
                    PlexError.PinExpired(
                        pinId,
                        "PIN ${pin.code} was not linked before it expired. Nothing was saved; request a new PIN and enter it at plex.tv/link.",
                    ),
                )
            }
            delay(intervalMs)
        }
    }

    suspend fun user(token: String): PlexResult<PlexUser> =
        resolveUrl("Load Plex account", context.endpoints.plexTv, "/api/v2/user").flatMap { url ->
            http.json("Load Plex account", url, PlexUser.serializer(), token = token)
        }

    suspend fun signIn(token: String): PlexResult<Session> = user(token).map { Session(it, token) }
}
