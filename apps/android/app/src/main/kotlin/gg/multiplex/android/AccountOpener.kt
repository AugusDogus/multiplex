package gg.multiplex.android

import gg.multiplex.core.auth.PlexAuth
import gg.multiplex.core.auth.Session
import gg.multiplex.core.discovery.Discovery
import gg.multiplex.core.discovery.UnreachableServer
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.reach.Attempt
import gg.multiplex.core.reach.ReachWhy
import gg.multiplex.core.reach.Reconnect
import gg.multiplex.core.reach.Unreached

/** Everything Home opens with. */
data class OpenedAccount(
    val session: Session,
    val server: VerifiedServer,
    /** Every server that answered, [server] among them, and those that did not. */
    val servers: List<VerifiedServer>,
    val unreachable: List<UnreachableServer>,
    val parts: HomeParts,
)

/** One try at a time to go from a saved sign-in to Home. Only plex.tv can refuse the sign-in. */
class AccountOpener(private val auth: PlexAuth, private val discovery: Discovery, private val loader: HomeLoader) {
    /**
     * Opens the account of [token] on [preferred], or on the first server that answers when the
     * account does not have that one. Another server never stands in for one that does not answer.
     * [tries] is how many failed before: a slow server gets longer each time.
     */
    suspend fun open(
        token: String,
        preferred: String?,
        tries: Int = 0,
        hurry: Boolean = true,
        watchChanges: () -> Int = { 0 },
        onSignedIn: (Session) -> Unit = {},
    ): Attempt<OpenedAccount> {
        val session = when (val signedIn = auth.signIn(token)) {
            is PlexResult.Err -> return failed(Unreached.ofPlex(signedIn.error))
            is PlexResult.Ok -> signedIn.value.also(onSignedIn)
        }
        val opened = openServer(session, preferred, tries, hurry, watchChanges)
        // plex.tv may have a newer access token for a server that refuses this one.
        val refused = opened is Attempt.Failed && opened.why.why == ReachWhy.Refused
        return if (refused) openServer(session, preferred, tries, hurry, watchChanges) else opened
    }

    private suspend fun openServer(session: Session, preferred: String?, tries: Int, hurry: Boolean, watchChanges: () -> Int): Attempt<OpenedAccount> {
        val survey = when (val found = discovery.survey(session.token, preferred, hurry, Reconnect.identityTimeoutMs(tries))) {
            is PlexResult.Err -> return failed(Unreached.ofPlex(found.error))
            is PlexResult.Ok -> found.value
        }
        val wanted = survey.unreachable.firstOrNull { it.resource.clientIdentifier == preferred }
        val server = survey.verified.firstOrNull { it.machineIdentifier == preferred } ?: survey.verified.firstOrNull()
        if (wanted != null || server == null) return failed(Unreached.ofUnverified(wanted ?: survey.unreachable.first(), survey))
        return when (val loaded = loader.load(session, server, watchChanges)) {
            is PlexResult.Err -> failed(Unreached.ofServer(server.machineIdentifier, survey, loaded.error))
            is PlexResult.Ok -> Attempt.Opened(OpenedAccount(session, server, survey.verified, survey.unreachable, loaded.value))
        }
    }

    private fun failed(why: Unreached?): Attempt<Nothing> = why?.let { Attempt.Failed(it) } ?: Attempt.Refused
}
