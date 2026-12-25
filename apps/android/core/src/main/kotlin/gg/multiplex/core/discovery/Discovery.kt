package gg.multiplex.core.discovery

import gg.multiplex.core.net.ConnectionAttempt
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.map
import gg.multiplex.core.net.errorOrNull
import gg.multiplex.core.net.resolveUrl
import gg.multiplex.core.net.valueOrNull
import kotlinx.coroutines.Job
import kotlinx.coroutines.async
import kotlinx.coroutines.cancelChildren
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.builtins.ListSerializer
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull

/** Connection candidate advertised by `plex.tv/api/v2/resources` (`*.plex.direct`, LAN, or relay). */
@Serializable
data class Connection(
    val protocol: String,
    val address: String,
    val port: Int,
    val uri: String,
    val local: Boolean,
    val relay: Boolean,
    @SerialName("IPv6") val ipv6: Boolean = false,
) {
    /** The scheme the URI really parses to; the advertised [protocol] field is not trusted. */
    private val scheme: String? get() = uri.toHttpUrlOrNull()?.scheme

    val isHttps: Boolean get() = scheme == "https"

    val isHttp: Boolean get() = scheme == "http"
}

@Serializable
data class Resource(
    val name: String,
    val product: String,
    val provides: String,
    val clientIdentifier: String,
    val accessToken: String? = null,
    val owned: Boolean = false,
    val httpsRequired: Boolean = false,
    val connections: List<Connection> = emptyList(),
) {
    val isServer: Boolean get() = provides.split(',').contains("server")
}

/** Whether insecure LAN HTTP candidates may be tried. Defaults to HTTPS-only: never silently downgrade. */
enum class SchemePolicy { HttpsOnly, AllowExplicitLanHttp }

sealed interface Candidate {
    data class Try(val connection: Connection, val priorityTier: Int) : Candidate
    data class Refused(val uri: String, val reason: String) : Candidate
}

/** A Plex Media Server whose `/identity` answered with the machine ID plex.tv advertised. */
data class VerifiedServer(
    val name: String,
    val machineIdentifier: String,
    val uri: String,
    val accessToken: String,
    val local: Boolean,
    val relay: Boolean,
    /** Owned by the signed-in account rather than shared with it. */
    val owned: Boolean = false,
)

/** A server plex.tv advertises that did not answer, and why. A [late] one had not failed yet: it is worth asking again. */
data class UnreachableServer(val resource: Resource, val error: PlexError, val late: Boolean = false)

data class ServerSurvey(val verified: List<VerifiedServer>, val unreachable: List<UnreachableServer>)

@Serializable
private data class IdentityContainer(@SerialName("MediaContainer") val container: Identity)

@Serializable
private data class Identity(val machineIdentifier: String)

object ConnectionRanking {
    /** Local HTTPS, remote HTTPS, relay HTTPS, then opt-in LAN HTTP. Mirrors `mpx-core-rs`. */
    fun priorityTier(connection: Connection): Int = when {
        connection.isHttps && connection.local && !connection.relay -> 0
        connection.isHttps && !connection.relay -> 1
        connection.isHttps -> 2
        connection.local && !connection.relay -> 3
        else -> 4
    }

    fun policyFor(context: PlexContext, resource: Resource): SchemePolicy =
        if (context.endpoints.allowsPlainHttpServers && !resource.httpsRequired) {
            SchemePolicy.AllowExplicitLanHttp
        } else {
            SchemePolicy.HttpsOnly
        }

    /** Deterministic candidate order; HTTP is refused (never rewritten) unless the policy allows LAN HTTP. */
    fun candidates(resource: Resource, policy: SchemePolicy): List<Candidate> =
        resource.connections
            .sortedWith(compareBy<Connection>({ priorityTier(it) }, { it.ipv6 }, { it.uri }))
            .map { connection ->
                val eligible = when (policy) {
                    SchemePolicy.HttpsOnly -> connection.isHttps
                    SchemePolicy.AllowExplicitLanHttp ->
                        connection.isHttps ||
                            (connection.local && !connection.relay && connection.isHttp)
                }
                if (eligible) {
                    Candidate.Try(connection, priorityTier(connection))
                } else {
                    Candidate.Refused(connection.uri, "refused: plain HTTP is not allowed under $policy")
                }
            }

    /** Verifies an observed `/identity` against the expected machine ID. */
    fun verify(expected: String, observed: String): Boolean = expected == observed

    /**
     * The server to use now, or null to keep waiting. [outcomes] are the probes of [ordered], null
     * while pending. The best verified probe wins at once when nothing ranked above it is pending,
     * and otherwise once [graceOver]. A relay (bandwidth-capped) or plain HTTP never wins that way
     * over a pending probe of a better tier.
     */
    fun settle(ordered: List<Candidate>, outcomes: List<PlexResult<VerifiedServer>?>, graceOver: Boolean): VerifiedServer? {
        val best = outcomes.indexOfFirst { it is PlexResult.Ok }
        val server = outcomes.getOrNull(best)?.valueOrNull() ?: return null
        val tier = tierOf(ordered[best])
        val pending = ordered.take(best).filterIndexed { index, _ -> outcomes[index] == null }
        val wins = pending.isEmpty() || (graceOver && (tier <= REMOTE_HTTPS_TIER || pending.all { tierOf(it) == tier }))
        return server.takeIf { wins }
    }

    private const val REMOTE_HTTPS_TIER = 1

    /** A refused candidate is never probed, so it settles at once and its tier never matters. */
    private fun tierOf(candidate: Candidate): Int = when (candidate) {
        is Candidate.Try -> candidate.priorityTier
        is Candidate.Refused -> Int.MAX_VALUE
    }
}

/** Client-direct PMS discovery: plex.tv resources, then machine-ID-verified connection probing. */
class Discovery(private val context: PlexContext, private val http: PlexHttp) {
    suspend fun resources(token: String): PlexResult<List<Resource>> =
        resolveUrl("List Plex resources", context.endpoints.plexTv, "/api/v2/resources?includeHttps=1&includeRelay=1")
            .flatMap { http.json("List Plex resources", it, ListSerializer(Resource.serializer()), token = token) }
            .map { all -> all.filter(Resource::isServer) }

    /**
     * Probes every eligible connection at once and returns the best one that verifies, without
     * waiting out dead addresses: see [ConnectionRanking.settle] for when a probe wins. The
     * probes that lose are cancelled.
     */
    suspend fun connect(resource: Resource, token: String): PlexResult<VerifiedServer> {
        val accessToken = resource.accessToken ?: token
        val ordered = ConnectionRanking.candidates(resource, ConnectionRanking.policyFor(context, resource))
        val outcomes = MutableList<PlexResult<VerifiedServer>?>(ordered.size) { null }
        val winner = coroutineScope {
            // A null event is the end of the grace that starts with the first verified probe.
            val events = Channel<IndexedValue<PlexResult<VerifiedServer>>?>(Channel.UNLIMITED)
            ordered.forEachIndexed { index, candidate ->
                launch { events.send(IndexedValue(index, probe(resource, candidate, accessToken))) }
            }
            var grace: Job? = null
            var graceOver = false
            while (outcomes.any { it == null }) {
                val event = events.receive()
                if (event == null) graceOver = true else outcomes[event.index] = event.value
                val settled = ConnectionRanking.settle(ordered, outcomes, graceOver)
                if (settled != null) {
                    coroutineContext.cancelChildren()
                    return@coroutineScope settled
                }
                if (grace == null && outcomes.any { it is PlexResult.Ok }) {
                    grace = launch {
                        delay(GRACE_MS)
                        events.send(null)
                    }
                }
            }
            null
        }
        if (winner != null) return PlexResult.ok(winner)
        val attempts = outcomes.flatMap { (it?.errorOrNull() as? PlexError.ServerUnreachable)?.attempts.orEmpty() }
        return PlexResult.err(
            PlexError.ServerUnreachable(
                resource.name,
                resource.clientIdentifier,
                attempts,
                "Could not verify \"${resource.name}\" on any of ${attempts.size} advertised connections. " +
                    "Your account and libraries are unchanged; check the server is online, then retry.",
            ),
        )
    }

    private suspend fun probe(resource: Resource, candidate: Candidate, accessToken: String): PlexResult<VerifiedServer> {
        fun failed(uri: String, outcome: String, message: String = outcome) =
            PlexResult.err(PlexError.ServerUnreachable(resource.name, resource.clientIdentifier, listOf(ConnectionAttempt(uri, outcome)), message))
        val connection = when (candidate) {
            is Candidate.Refused -> return failed(candidate.uri, candidate.reason)
            is Candidate.Try -> candidate.connection
        }
        // Probe unauthenticated: no token goes anywhere until the machine ID is verified.
        val identity = resolveUrl("Verify Plex Media Server identity", connection.uri, "/identity").flatMap {
            http.json("Verify Plex Media Server identity", it, IdentityContainer.serializer(), timeoutMs = 4_000)
        }
        val observed = when (identity) {
            is PlexResult.Err -> return failed(connection.uri, "unreachable: ${identity.error.message}", identity.error.message)
            is PlexResult.Ok -> identity.value.container.machineIdentifier
        }
        if (!ConnectionRanking.verify(resource.clientIdentifier, observed)) {
            return failed(connection.uri, "machine ID mismatch: expected ${resource.clientIdentifier}, got $observed")
        }
        return PlexResult.ok(
            VerifiedServer(resource.name, resource.clientIdentifier, connection.uri, accessToken, connection.local, connection.relay, resource.owned),
        )
    }

    /** The first advertised media server that verifies, trying each server in order. */
    suspend fun firstServer(token: String): PlexResult<VerifiedServer> = resources(token).flatMap { servers ->
        val failures = mutableListOf<PlexError.ServerUnreachable>()
        for (server in servers) {
            when (val connected = connect(server, token)) {
                is PlexResult.Ok -> return@flatMap connected
                is PlexResult.Err -> (connected.error as? PlexError.ServerUnreachable)?.let(failures::add) ?: return@flatMap connected
            }
        }
        PlexResult.err(noneVerified(failures))
    }

    /**
     * Every advertised media server that verifies, probed concurrently. Owned servers come first,
     * then shared ones, each group in plex.tv order. Unreachable servers are skipped; the call
     * only fails when none verify.
     */
    suspend fun allServers(token: String): PlexResult<List<VerifiedServer>> = survey(token).map { it.verified }

    /**
     * [allServers], and which advertised servers did not answer. With [hurry], it stops waiting
     * [LATE_MS] after the server to open is certain: the [preferred] one, else the first in
     * [allServers] order. Servers still being probed then come back as late.
     */
    suspend fun survey(token: String, preferred: String? = null, hurry: Boolean = false): PlexResult<ServerSurvey> = resources(token).flatMap { servers ->
        val results = coroutineScope {
            val probes = servers.map { it to async { connect(it, token) } }
            if (hurry) {
                // Asked in the order they would be opened, so a better one that is still pending is waited for.
                probes.sortedWith(compareBy({ (server, _) -> server.clientIdentifier != preferred }, { (server, _) -> !server.owned }))
                    .firstOrNull { (_, probe) -> probe.await() is PlexResult.Ok }
                withTimeoutOrNull(LATE_MS) { probes.forEach { (_, probe) -> probe.join() } }
            } else {
                probes.forEach { (_, probe) -> probe.join() }
            }
            probes.map { (server, probe) -> server to if (probe.isCompleted) probe.await() else null.also { probe.cancel() } }
        }
        val verified = results.mapNotNull { (_, result) -> result?.valueOrNull() }.sortedByDescending { it.owned }
        if (verified.isNotEmpty()) {
            PlexResult.ok(ServerSurvey(verified, results.mapNotNull { (resource, result) -> if (result == null) late(resource) else result.errorOrNull()?.let { UnreachableServer(resource, it) } }))
        } else {
            PlexResult.err(noneVerified(results.mapNotNull { (_, result) -> result?.errorOrNull() as? PlexError.ServerUnreachable }))
        }
    }

    private fun late(resource: Resource): UnreachableServer {
        val message = "\"${resource.name}\" has not answered yet. Your other servers work; retry it in a moment."
        return UnreachableServer(resource, PlexError.ServerUnreachable(resource.name, resource.clientIdentifier, emptyList(), message), late = true)
    }

    private fun noneVerified(failures: List<PlexError.ServerUnreachable>): PlexError {
        val first = failures.firstOrNull()
            ?: return PlexError.NoServerFound("This Plex account has no media servers. Add or share a server at plex.tv, then sign in again.")
        return if (failures.size == 1) {
            first
        } else {
            PlexError.ServerUnreachable(
                failures.joinToString { it.name },
                first.machineIdentifier,
                failures.flatMap { it.attempts },
                "None of your ${failures.size} media servers could be verified on any advertised connection. " +
                    "Your account and libraries are unchanged; check a server is online, then retry.",
            )
        }
    }

    private companion object {
        /** How long a verified connection waits for better-ranked ones still being probed. */
        const val GRACE_MS = 300L
        /** Long enough for a healthy remote server to answer; a dead one takes four seconds to give up on. */
        const val LATE_MS = 1_000L
    }
}
