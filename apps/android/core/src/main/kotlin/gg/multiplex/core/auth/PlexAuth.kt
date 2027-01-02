package gg.multiplex.core.auth

import gg.multiplex.core.net.HttpMethod
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.map
import gg.multiplex.core.net.resolveUrl
import kotlinx.coroutines.channels.ReceiveChannel
import kotlinx.coroutines.delay
import kotlinx.coroutines.withTimeoutOrNull
import kotlinx.serialization.Serializable
import java.net.URLEncoder
import java.time.Instant
import java.time.format.DateTimeParseException

/**
 * `/api/v2/pins` linking session. The short [code] is what users type at plex.tv/link; a strong
 * PIN's is long, and only Plex's own sign-in page takes it.
 */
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
    suspend fun createPin(): PlexResult<Pin> = create(context.endpoints.plexTv, strong = false)

    /**
     * A strong PIN, for [signInPage]. Made at `clients.plex.tv`, where the page looks it up:
     * plex.tv has no IPv6 address, so a PIN made there can seem to come from another device, and
     * the page then warns of an attack.
     */
    suspend fun createStrongPin(): PlexResult<Pin> = create(context.endpoints.clients, strong = true)

    private suspend fun create(host: String, strong: Boolean): PlexResult<Pin> =
        resolveUrl("Create Plex PIN", host, "/api/v2/pins?strong=$strong").flatMap { url ->
            http.json("Create Plex PIN", url, Pin.serializer(), method = HttpMethod.POST)
        }

    /**
     * Plex's own sign-in page for a strong [pin], or null where there is none. It carries no
     * `forwardUrl`: besides web addresses the page takes only the schemes of a few apps it knows,
     * and with any other, such as `multiplex://`, it does not start at all.
     */
    fun signInPage(pin: Pin): String? = context.endpoints.signInPage?.let { page ->
        val query = listOf(
            "clientID" to context.identity.clientIdentifier,
            "code" to pin.code,
            "context[device][product]" to context.identity.product,
        ).joinToString("&") { (name, value) -> "${encoded(name)}=${encoded(value)}" }
        "$page#?$query"
    }

    suspend fun checkPin(pinId: Long): PlexResult<Pin> = check(context.endpoints.plexTv, "/api/v2/pins/$pinId")

    /** The strong PIN as it is now. Plex wants its code along with its id. */
    suspend fun checkStrongPin(pin: Pin): PlexResult<Pin> = check(context.endpoints.clients, "/api/v2/pins/${pin.id}?code=${encoded(pin.code)}")

    private suspend fun check(host: String, path: String): PlexResult<Pin> =
        resolveUrl("Check Plex PIN", host, path).flatMap { url -> http.json("Check Plex PIN", url, Pin.serializer()) }

    /**
     * Poll until the strong [pin] is linked or no longer can be, and at once whenever [checkNow]
     * has something. A check that fails for now says nothing about the PIN: the phone changes
     * networks, or its owner is in another app for a code, while Plex's page is open. Once they
     * are back ([isBack]) and Plex says that nobody signed in on it, [givesUp] decides whether to
     * end with null.
     */
    suspend fun waitForStrongToken(pin: Pin, intervalMs: Long, checkNow: ReceiveChannel<Unit>, isBack: () -> Boolean, givesUp: () -> Boolean): PlexResult<String>? {
        while (true) {
            // Asked before Plex is: whoever comes back while it answers gets a check of their own.
            val back = isBack()
            when (val checked = checkStrongPin(pin)) {
                is PlexResult.Ok -> when (val status = checked.value.status(clock())) {
                    is PinStatus.Linked -> return PlexResult.ok(status.token)
                    PinStatus.Expired -> return expired(pin)
                    is PinStatus.Pending -> if (back && givesUp()) return null
                }
                is PlexResult.Err -> when (val error = checked.error) {
                    is PlexError.Network -> if (pin.status(clock()) is PinStatus.Expired) return expired(pin)
                    is PlexError.Http -> when {
                        // Plex forgets a PIN once it expires.
                        error.status == HTTP_NOT_FOUND -> return expired(pin)
                        error.status < HTTP_SERVER_ERROR && error.status != HTTP_TOO_MANY_REQUESTS -> return checked
                    }
                    else -> return checked
                }
            }
            withTimeoutOrNull(intervalMs) { checkNow.receive() }
        }
    }

    private fun expired(pin: Pin): PlexResult<Nothing> = PlexResult.err(
        PlexError.PinExpired(pin.id, "The Plex sign-in ran out before it was finished. Nothing was saved. Try signing in again."),
    )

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
                        "The code ${pin.code} ran out before it was entered. Nothing was saved. Get a new code and enter it at plex.tv/link.",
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

    private companion object {
        const val HTTP_NOT_FOUND = 404
        const val HTTP_TOO_MANY_REQUESTS = 429
        const val HTTP_SERVER_ERROR = 500

        fun encoded(value: String): String = URLEncoder.encode(value, "UTF-8")
    }
}
