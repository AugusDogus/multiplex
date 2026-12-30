package gg.multiplex.core.reach

import gg.multiplex.core.net.PlexError

/** How a server is gone: it does not answer, or only with an error, as it does while it starts. The words are the ones every Multiplex app uses. */
enum class ServerLoss(val reason: String) {
    Silent("It does not answer. It may be off, or on a network this device cannot get to."),
    Failing("It answers, but only with an error. It may still be starting."),
    ;

    /** A whole message about [server], or whichever it is. */
    fun message(server: String?): String = "${title(server)}. $reason Try again in a moment."

    companion object {
        fun title(server: String?): String = "Cannot reach ${server ?: "your Plex server"}"

        fun message(server: String, answered: Boolean): String = (if (answered) Failing else Silent).message(server)

        /** Null when the server did answer, and [error] is about something else. */
        fun of(error: PlexError): ServerLoss? = when (error) {
            is PlexError.Network -> Silent
            is PlexError.Http -> Failing.takeIf { error.status >= SERVER_ERROR }
            is PlexError.ServerUnreachable -> if (error.answered) Failing else Silent
            else -> null
        }

        private const val SERVER_ERROR = 500
    }
}
