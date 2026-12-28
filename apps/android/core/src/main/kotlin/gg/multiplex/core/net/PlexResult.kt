package gg.multiplex.core.net

/** Expected failures travel as values; exceptions are reserved for programmer errors. */
sealed interface PlexResult<out T> {
    data class Ok<out T>(val value: T) : PlexResult<T>
    data class Err(val error: PlexError) : PlexResult<Nothing>

    companion object {
        fun <T> ok(value: T): PlexResult<T> = Ok(value)
        fun err(error: PlexError): PlexResult<Nothing> = Err(error)
    }
}

inline fun <T, R> PlexResult<T>.map(transform: (T) -> R): PlexResult<R> = when (this) {
    is PlexResult.Ok -> PlexResult.Ok(transform(value))
    is PlexResult.Err -> this
}

inline fun <T, R> PlexResult<T>.flatMap(transform: (T) -> PlexResult<R>): PlexResult<R> = when (this) {
    is PlexResult.Ok -> transform(value)
    is PlexResult.Err -> this
}

fun <T> PlexResult<T>.valueOrNull(): T? = (this as? PlexResult.Ok)?.value

fun <T> PlexResult<T>.errorOrNull(): PlexError? = (this as? PlexResult.Err)?.error

/** One advertised connection that was tried (or refused) while verifying a server. */
data class ConnectionAttempt(val uri: String, val outcome: String)

enum class SyncPlayFailure { ConnectFailed, Timeout, NotConnected, UnsafeEndpoint }

/**
 * Structured, user-recoverable failures. Every [message] is for a viewer: what went wrong and what
 * to do, without addresses, status codes or exception texts. Those are in [details], which the UI
 * shows only when asked; tokens are always redacted from URLs.
 */
sealed interface PlexError {
    val message: String
    val details: String? get() = null

    data class Http(val operation: String, val url: String, val status: Int, override val message: String) : PlexError {
        override val details get() = "$operation: HTTP $status from $url"
    }
    data class Network(val operation: String, val url: String, val reason: String, override val message: String) : PlexError {
        override val details get() = "$operation: $reason ($url)"
    }
    data class Decode(val operation: String, val url: String, val reason: String, override val message: String) : PlexError {
        override val details get() = "$operation: $reason ($url)"
    }
    data class PinExpired(val pinId: Long, override val message: String) : PlexError
    data class NoServerFound(override val message: String) : PlexError
    data class ServerUnreachable(
        val name: String,
        val machineIdentifier: String,
        val attempts: List<ConnectionAttempt>,
        override val message: String,
        /** Whether something answered at one of its addresses, only with an error. */
        val answered: Boolean = false,
    ) : PlexError {
        override val details get() = attempts.joinToString("\n") { "${it.uri}: ${it.outcome}" }.ifBlank { null }
    }
    data class ItemNotFound(val key: String, override val message: String) : PlexError

    /** A Plex key was not a server-relative path, so no authenticated request was made for it. */
    data class UnsafeServerPath(val key: String, override val message: String, override val details: String) : PlexError
    data class PlaybackUnsupported(val ratingKey: String, override val message: String) : PlexError

    /** The item cannot go in that playlist (a container, or another media type); nothing was sent. */
    data class NotPlaylistable(val ratingKey: String, override val message: String) : PlexError
    data class SyncPlay(val reason: SyncPlayFailure, override val message: String, override val details: String? = null) : PlexError

    /** plex.tv refused the PIN for a protected Plex Home profile; the current profile is unchanged. */
    data class ProfilePin(val userUuid: String, override val message: String) : PlexError

    /** A local download could not be written or read; the server copy is untouched. */
    data class Download(val ratingKey: String, override val message: String, override val details: String? = null) : PlexError
}
