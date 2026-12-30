package gg.multiplex.core.net

import gg.multiplex.core.reach.ServerLoss
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withContext
import kotlinx.serialization.DeserializationStrategy
import kotlinx.serialization.json.Json
import okhttp3.Call
import okhttp3.Callback
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import okhttp3.Response
import java.io.IOException
import java.util.concurrent.TimeUnit
import kotlin.coroutines.resume

/** Lenient JSON for Plex payloads: unknown keys are ignored, required keys still fail decoding. */
val PlexJson: Json = Json {
    ignoreUnknownKeys = true
    explicitNulls = false
    encodeDefaults = true
}

enum class HttpMethod { GET, POST, PUT, DELETE }

/** Thin typed HTTP boundary over OkHttp. Every response is decoded here or rejected as a value. */
class PlexHttp(
    private val client: OkHttpClient,
    val identity: ClientIdentity,
) {
    suspend fun <T> json(
        operation: String,
        url: HttpUrl,
        decoder: DeserializationStrategy<T>,
        token: String? = null,
        method: HttpMethod = HttpMethod.GET,
        body: String? = null,
        timeoutMs: Long? = null,
        headers: Map<String, String> = emptyMap(),
        /** The server that is asked, as the viewer knows it. */
        server: String? = null,
        /** Gets the answer as it came, once it was understood. */
        onAnswer: (String) -> Unit = {},
    ): PlexResult<T> = when (val raw = execute(operation, url, token, method, body, timeoutMs, headers = headers, server = server)) {
        is PlexResult.Err -> raw
        is PlexResult.Ok -> decoded(operation, url, decoder, raw.value).also { if (it is PlexResult.Ok) onAnswer(raw.value) }
    }

    /** Callers are often on the main thread, where decoding a Home load, slowest the first time, would drop frames. */
    suspend fun <T> decoded(operation: String, url: HttpUrl, decoder: DeserializationStrategy<T>, text: String): PlexResult<T> =
        withContext(Dispatchers.Default) { decode(operation, url, decoder, text) }

    private fun <T> decode(operation: String, url: HttpUrl, decoder: DeserializationStrategy<T>, text: String): PlexResult<T> =
        try {
            PlexResult.ok(Lenient.decode(decoder, text))
        } catch (e: IllegalArgumentException) {
            // A SerializationException is one of these too. It goes on to quote the answer, which may hold a token.
            PlexResult.err(PlexError.Decode(operation, redact(url), e.message?.lineSequence()?.first() ?: "unreadable JSON", unreadable(url)))
        }

    suspend fun empty(
        operation: String,
        url: HttpUrl,
        token: String? = null,
        method: HttpMethod = HttpMethod.POST,
        body: String? = null,
        headers: Map<String, String> = emptyMap(),
        server: String? = null,
    ): PlexResult<Unit> = execute(operation, url, token, method, body, null, headers = headers, server = server).map { }

    /** Raw body for the few plex.tv endpoints that only answer in XML (for example `/api/users`). */
    suspend fun xml(
        operation: String,
        url: HttpUrl,
        token: String? = null,
    ): PlexResult<String> = execute(operation, url, token, HttpMethod.GET, null, null, accept = "application/xml")

    private suspend fun execute(
        operation: String,
        url: HttpUrl,
        token: String?,
        method: HttpMethod,
        body: String?,
        timeoutMs: Long?,
        accept: String = "application/json",
        headers: Map<String, String> = emptyMap(),
        server: String? = null,
    ): PlexResult<String> {
        val builder = Request.Builder().url(url).header("Accept", accept)
        // Per-call headers win over the identity, for endpoints that only answer some products.
        (identity.headers + headers).forEach { (name, value) -> builder.header(name, value) }
        if (token != null) builder.header("X-Plex-Token", token)
        val requestBody = (body ?: "").toRequestBody("application/json".toMediaType())
        when (method) {
            HttpMethod.GET -> builder.get()
            HttpMethod.POST -> builder.post(requestBody)
            HttpMethod.PUT -> builder.put(requestBody)
            HttpMethod.DELETE -> builder.delete()
        }
        // Never follow redirects: a token could leak off-origin, and an unauthenticated
        // `/identity` probe could be redirected to spoof another server's identity.
        val callClient = client.newBuilder().apply {
            if (timeoutMs != null) {
                callTimeout(timeoutMs, TimeUnit.MILLISECONDS)
                readTimeout(timeoutMs, TimeUnit.MILLISECONDS)
            }
            followRedirects(false)
            followSslRedirects(false)
        }.build()
        val call = callClient.newCall(builder.build())
        return suspendCancellableCoroutine { continuation ->
            continuation.invokeOnCancellation { call.cancel() }
            call.enqueue(object : Callback {
                override fun onFailure(call: Call, e: IOException) {
                    continuation.resume(
                        PlexResult.err(
                            PlexError.Network(operation, redact(url), e.message ?: e.javaClass.simpleName, unanswered(url, server, ServerLoss.Silent)),
                        ),
                    )
                }

                override fun onResponse(call: Call, response: Response) {
                    response.use { continuation.resume(read(operation, url, it, server)) }
                }
            })
        }
    }

    private fun read(operation: String, url: HttpUrl, response: Response, server: String?): PlexResult<String> {
        // Reading the body can still time out or reset after headers arrived; that is a value, not a crash.
        val text = try {
            response.body.string()
        } catch (e: IOException) {
            return PlexResult.err(
                PlexError.Network(operation, redact(url), e.message ?: e.javaClass.simpleName, unanswered(url, server, ServerLoss.Silent)),
            )
        }
        if (response.isSuccessful) return PlexResult.ok(text)
        val who = asked(url)
        val message = when (response.code) {
            // Plex forgets a room once it ends, and says the same to whoever was not invited.
            in 403..404 if url.encodedPath.startsWith("/rooms/") -> "This Watch Together room has ended, or you are not invited to it. Ask the host for a new link."
            401 -> "$who refuses this sign-in. Close and reopen Multiplex to connect again."
            403 -> "$who does not allow this account to do that. The server's owner can change what it may do."
            404 -> "$who no longer has this. It may have been moved or removed."
            429 -> "$who is busy. Wait a minute, then try again."
            in 500..599 -> unanswered(url, server, ServerLoss.Failing)
            else -> "$who ran into a problem. Try again in a moment."
        }
        return PlexResult.err(PlexError.Http(operation, redact(url), response.code, message))
    }

    companion object {
        /** Who answers [url], as a viewer knows them. */
        fun asked(url: HttpUrl): String = if (url.host == "plex.tv" || url.host.endsWith(".plex.tv")) "Plex" else "Your Plex server"

        /** A server at home that does not answer is most often off or starting, and seldom this device's connection. */
        private fun unanswered(url: HttpUrl, server: String?, loss: ServerLoss): String = when {
            server != null || asked(url) != "Plex" -> loss.message(server)
            loss == ServerLoss.Silent -> "Cannot reach plex.tv. It does not answer. Check this device's network connection."
            else -> "Cannot reach plex.tv. It answers only with an error. It may work again soon."
        }

        fun unreadable(url: HttpUrl): String = "${asked(url)} sent an answer Multiplex could not read. Try again in a moment. If it keeps happening, Multiplex or the server may need an update."

        /** Never leak `X-Plex-Token` into logs or error messages. */
        fun redact(url: HttpUrl): String =
            if (url.queryParameter("X-Plex-Token") == null) {
                url.toString()
            } else {
                url.newBuilder().setQueryParameter("X-Plex-Token", "redacted").build().toString()
            }
    }
}

/**
 * Resolves the server-relative [path] against [base]. Plex keys from servers or rooms are
 * untrusted: absolute URLs, `//host` references and backslash tricks are refused, and the result
 * must stay on [base]'s origin, so an authenticated request can never be redirected off-server.
 */
fun resolveUrl(operation: String, base: String, path: String): PlexResult<HttpUrl> {
    val baseUrl = base.toHttpUrlOrNull()
        ?: return PlexResult.err(
            PlexError.Network(operation, base, "not a valid address", "Your Plex server gave an address that does not work. Sign out and in again to refresh it."),
        )
    val unsafe = PlexError.UnsafeServerPath(
        path,
        "Your Plex server pointed somewhere else for this, so Multiplex did not follow it. Pick something else.",
        "$operation: \"$path\" is not a path on ${baseUrl.host}, so no token was sent",
    )
    if (!path.startsWith("/") || path.startsWith("//") || '\\' in path) return PlexResult.err(unsafe)
    val resolved = baseUrl.resolve(path)
    val sameOrigin = resolved != null && resolved.scheme == baseUrl.scheme && resolved.host == baseUrl.host && resolved.port == baseUrl.port
    return if (resolved == null || !sameOrigin) PlexResult.err(unsafe) else PlexResult.ok(resolved)
}
