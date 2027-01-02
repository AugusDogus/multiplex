package gg.multiplex.core.reach

import gg.multiplex.core.discovery.ServerSurvey
import gg.multiplex.core.discovery.UnreachableServer
import gg.multiplex.core.net.PlexError

/** Why a signed-in account could not be opened. A sign-in that plex.tv refuses is none of these. */
enum class ReachWhy {
    /** plex.tv does not answer, or only with an error. It says where the servers are. */
    Plex,
    PlexError,

    /** The server does not answer, or only with an error. */
    Server,
    ServerError,

    /** The server refuses the access token that plex.tv gives for it. */
    Refused,
    NoServers,
}

/** One of the account's servers, and whether it answered just now. */
data class ServerChoice(val machineIdentifier: String, val name: String, val reachable: Boolean)

/** @param servers every server of the account, as far as plex.tv said */
data class Unreached(val why: ReachWhy, val server: ServerChoice? = null, val servers: List<ServerChoice> = emptyList()) {
    /** Another of the viewer's servers that answers, to offer in place of the one that does not. */
    val other: ServerChoice? get() = servers.firstOrNull { it.reachable && it.machineIdentifier != server?.machineIdentifier }

    companion object {
        /** What a failed request to plex.tv means; null when it refused the sign-in itself. */
        fun ofPlex(error: PlexError): Unreached? = when (error) {
            is PlexError.Http -> if (error.status == UNAUTHORIZED) null else Unreached(ReachWhy.PlexError)
            is PlexError.Network -> Unreached(ReachWhy.Plex)
            is PlexError.NoServerFound -> Unreached(ReachWhy.NoServers)
            else -> Unreached(ReachWhy.PlexError)
        }

        /** What it means that [server] of [survey] said who it is but failed to open. */
        fun ofServer(server: String, survey: ServerSurvey, error: PlexError): Unreached {
            val why = when {
                error is PlexError.Network -> ReachWhy.Server
                error is PlexError.Http && error.status == UNAUTHORIZED -> ReachWhy.Refused
                else -> ReachWhy.ServerError
            }
            val servers = choices(survey).map { if (it.machineIdentifier == server) it.copy(reachable = false) else it }
            return Unreached(why, servers.firstOrNull { it.machineIdentifier == server }, servers)
        }

        /** What it means that [server] did not say who it is. */
        fun ofUnverified(server: UnreachableServer, survey: ServerSurvey): Unreached {
            val answered = (server.error as? PlexError.ServerUnreachable)?.answered == true
            val servers = choices(survey)
            return Unreached(if (answered) ReachWhy.ServerError else ReachWhy.Server, servers.firstOrNull { it.machineIdentifier == server.resource.clientIdentifier }, servers)
        }

        private fun choices(survey: ServerSurvey): List<ServerChoice> =
            survey.verified.map { ServerChoice(it.machineIdentifier, it.name, reachable = true) } +
                survey.unreachable.map { ServerChoice(it.resource.clientIdentifier, it.resource.name, reachable = false) }

        private const val UNAUTHORIZED = 401
    }
}

/** When the server is tried again; [Waiting.untilMs] is on the clock the tries run by. */
sealed interface NextTry {
    data object Trying : NextTry
    data class Waiting(val untilMs: Long) : NextTry {
        fun secondsLeft(nowMs: Long): Long = (maxOf(0, untilMs - nowMs) + 999) / 1_000
    }
}

/** Signed in, but the server has not answered yet. [server] and [user] are the ones this device remembers. */
data class Reaching(
    val server: String? = null,
    val user: String? = null,
    /** Why the last try failed; none has yet without it. */
    val failure: Unreached? = null,
    /** Whether the first try has taken long enough to say so. */
    val slow: Boolean = false,
    val next: NextTry = NextTry.Trying,
) {
    /** Whether there is more to say than that it connects. */
    val hasCard: Boolean get() = failure != null || slow

    private val serverName: String get() = failure?.server?.name ?: server ?: "your Plex server"

    val connecting: String get() = "Connecting to $serverName"

    val title: String
        get() = when {
            failure == null -> "Waiting for $serverName"
            failure.why == ReachWhy.NoServers -> "No server to connect to"
            failure.why == ReachWhy.Plex || failure.why == ReachWhy.PlexError -> "Cannot reach plex.tv"
            else -> ServerLoss.title(serverName)
        }

    /** Whether there can be servers to choose from: not once plex.tv said that the account has none. */
    val hasServers: Boolean get() = failure?.why != ReachWhy.NoServers

    /** Whether plex.tv, which has the account's [profiles], can switch to another of them now. */
    fun canSwitchProfile(profiles: Int): Boolean = profiles > 1 && failure?.why != ReachWhy.Plex && failure?.why != ReachWhy.PlexError

    /** Whether the server may be on the home network, as far as one can tell from here. */
    val mayBeAtHome: Boolean get() = failure?.why == ReachWhy.Server

    /** The words every Multiplex app uses. */
    val reason: String get() = reason(homeBlocked = false)

    /** [reason] over a page that is open, and what there is to see of it: all from last time, or it [lacks] something. */
    fun notice(homeBlocked: Boolean, lacks: Boolean): String =
        "${why(homeBlocked)} ${if (lacks) "What is missing here comes as soon as it is back." else "You are seeing what was here last time."}"

    /** With [homeBlocked] Android keeps the app from the home network, which can be all that is wrong. */
    fun reason(homeBlocked: Boolean): String =
        "${why(homeBlocked)} ${user?.let { "You are still signed in as $it." } ?: "You are still signed in."}"

    /** Only what is wrong. */
    val why: String get() = why(homeBlocked = false)

    private fun why(homeBlocked: Boolean): String =
        if (homeBlocked && mayBeAtHome) {
            "It does not answer. $HOME_BLOCKED"
        } else {
            when (failure?.why) {
                null -> "It is taking a long time to answer."
                ReachWhy.Plex -> "It says where your servers are, and it does not answer. Check this device's network connection."
                ReachWhy.PlexError -> "It says where your servers are, and it answers only with an error. It may work again soon."
                ReachWhy.Server -> ServerLoss.Silent.reason
                ReachWhy.ServerError -> ServerLoss.Failing.reason
                ReachWhy.Refused -> "It refuses this sign-in. Its owner may have removed your access, or it cannot check with plex.tv right now."
                ReachWhy.NoServers -> "This Plex account has no server yet. Add or share one at plex.tv."
            }
        }

    fun status(nowMs: Long): String = when (next) {
        is NextTry.Waiting -> "Trying again in ${next.secondsLeft(nowMs)} s"
        NextTry.Trying -> if (failure == null) "Still trying" else "Trying again"
    }

    companion object {
        const val HOME_BLOCKED = "It may be on your home network, which Android does not let Multiplex reach yet."
    }
}
