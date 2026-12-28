package gg.multiplex.core.net

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withContext
import kotlinx.serialization.DeserializationStrategy
import kotlinx.serialization.SerializationException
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
    ): PlexResult<T> = when (val raw = execute(operation, url, token, method, body, timeoutMs, headers = headers)) {
        is PlexResult.Err -> raw
        // Callers are often on the main thread, where decoding a Home load, slowest the first time, would drop frames.
        is PlexResult.Ok -> withContext(Dispatchers.Default) { decode(operation, url, decoder, raw.value) }
    }

    private fun <T> decode(operation: String, url: HttpUrl, decoder: DeserializationStrategy<T>, text: String): PlexResult<T> =
        try {
            PlexResult.ok(PlexJson.decodeFromString(decoder, text))
        } catch (e: SerializationException) {
            PlexResult.err(
                PlexError.Decode(
                    operation,
                    redact(url),
                    "$operation returned a response Multiplex could not read (${e.message}). Nothing was changed; " +
                        "the server may be running an unsupported version.",
                ),
            )
        } catch (e: IllegalArgumentException) {
            PlexResult.err(PlexError.Decode(operation, redact(url), "$operation returned malformed JSON (${e.message})."))
        }

    suspend fun empty(
        operation: String,
        url: HttpUrl,
        token: String? = null,
        method: HttpMethod = HttpMethod.POST,
        body: String? = null,
        headers: Map<String, String> = emptyMap(),
    ): PlexResult<Unit> = execute(operation, url, token, method, body, null, headers = headers).map { }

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
                            PlexError.Network(
                                operation,
                                redact(url),
                                "$operation could not reach ${url.host} (${e.message ?: e.javaClass.simpleName}). " +
                                    "Check the network connection, then retry.",
                            ),
                        ),
                    )
                }

                override fun onResponse(call: Call, response: Response) {
                    response.use { continuation.resume(read(operation, url, it)) }
                }
            })
        }
    }

    private fun read(operation: String, url: HttpUrl, response: Response): PlexResult<String> {
        // Reading the body can still time out or reset after headers arrived; that is a value, not a crash.
        val text = try {
            response.body.string()
        } catch (e: IOException) {
            return PlexResult.err(
                PlexError.Network(
                    operation,
                    redact(url),
                    "$operation lost the connection to ${url.host} while reading the response (${e.message ?: e.javaClass.simpleName}). " +
                        "Nothing was changed; check the network connection, then retry.",
                ),
            )
        }
        if (response.isSuccessful) return PlexResult.ok(text)
        val hint = when (response.code) {
            401 -> "It refuses this sign-in. Close and reopen Multiplex to connect again."
            404 -> "The resource no longer exists on the server."
            else -> "Retry shortly; if it keeps failing, check the server logs."
        }
        return PlexResult.err(
            PlexError.Http(operation, redact(url), response.code, "$operation failed with HTTP ${response.code}. $hint"),
        )
    }

    companion object {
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
            PlexError.Network(operation, base, "$operation has an invalid address ($base). Nothing was sent; sign in again to refresh server addresses."),
        )
    val unsafe = PlexError.UnsafeServerPath(
        path,
        "$operation was refused: \"$path\" is not a path on ${baseUrl.host}, so no token was sent. " +
            "Pick another item; if this keeps happening, the server returned unexpected metadata.",
    )
    if (!path.startsWith("/") || path.startsWith("//") || '\\' in path) return PlexResult.err(unsafe)
    val resolved = baseUrl.resolve(path)
    val sameOrigin = resolved != null && resolved.scheme == baseUrl.scheme && resolved.host == baseUrl.host && resolved.port == baseUrl.port
    return if (resolved == null || !sameOrigin) PlexResult.err(unsafe) else PlexResult.ok(resolved)
}
