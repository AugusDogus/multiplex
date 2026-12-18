package gg.multiplex.core.discovery

import gg.multiplex.core.net.ConnectionAttempt
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.map
import gg.multiplex.core.net.resolveUrl
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.builtins.ListSerializer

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
    /** True only when both the declared protocol and the URI scheme are HTTPS. */
    val isHttps: Boolean get() = protocol == "https" && uri.startsWith("https://")
}

@Serializable
data class Resource(
    val name: String,
    val product: String,
    val provides: String,
    val clientIdentifier: String,
    val accessToken: String? = null,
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
)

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
                            (connection.local && !connection.relay && connection.protocol == "http" && connection.uri.startsWith("http://"))
                }
                if (eligible) {
                    Candidate.Try(connection, priorityTier(connection))
                } else {
                    Candidate.Refused(connection.uri, "refused: plain HTTP is not allowed under $policy")
                }
            }

    /** Verifies an observed `/identity` against the expected machine ID. */
    fun verify(expected: String, observed: String): Boolean = expected == observed
}

/** Client-direct PMS discovery: plex.tv resources, then machine-ID-verified connection probing. */
class Discovery(private val context: PlexContext, private val http: PlexHttp) {
    suspend fun resources(token: String): PlexResult<List<Resource>> =
        resolveUrl("List Plex resources", context.endpoints.plexTv, "/api/v2/resources?includeHttps=1&includeRelay=1")
            .flatMap { http.json("List Plex resources", it, ListSerializer(Resource.serializer()), token = token) }
            .map { all -> all.filter(Resource::isServer) }

    suspend fun connect(resource: Resource, token: String): PlexResult<VerifiedServer> {
        val attempts = mutableListOf<ConnectionAttempt>()
        val accessToken = resource.accessToken ?: token
        for (candidate in ConnectionRanking.candidates(resource, ConnectionRanking.policyFor(context, resource))) {
            when (candidate) {
                is Candidate.Refused -> attempts += ConnectionAttempt(candidate.uri, candidate.reason)
                is Candidate.Try -> {
                    val uri = candidate.connection.uri
                    val identity = resolveUrl("Verify Plex Media Server identity", uri, "/identity").flatMap {
                        http.json("Verify Plex Media Server identity", it, IdentityContainer.serializer(), token = accessToken, timeoutMs = 4_000)
                    }
                    when (identity) {
                        is PlexResult.Err -> attempts += ConnectionAttempt(uri, "unreachable: ${identity.error.message}")
                        is PlexResult.Ok -> {
                            val observed = identity.value.container.machineIdentifier
                            if (!ConnectionRanking.verify(resource.clientIdentifier, observed)) {
                                attempts += ConnectionAttempt(uri, "machine ID mismatch: expected ${resource.clientIdentifier}, got $observed")
                            } else {
                                return PlexResult.ok(
                                    VerifiedServer(resource.name, resource.clientIdentifier, uri, accessToken, candidate.connection.local, candidate.connection.relay),
                                )
                            }
                        }
                    }
                }
            }
        }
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

    suspend fun firstServer(token: String): PlexResult<VerifiedServer> = resources(token).flatMap { servers ->
        val first = servers.firstOrNull()
            ?: return@flatMap PlexResult.err(
                PlexError.NoServerFound("This Plex account has no media servers. Add or share a server at plex.tv, then sign in again."),
            )
        connect(first, token)
    }
}
