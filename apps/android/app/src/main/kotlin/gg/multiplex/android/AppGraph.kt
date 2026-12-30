package gg.multiplex.android

import android.content.Context
import android.os.Build
import gg.multiplex.android.downloads.DownloadAccount
import gg.multiplex.android.downloads.DownloadHost
import gg.multiplex.android.downloads.DownloadManager
import gg.multiplex.android.downloads.ProgressQueueStore
import gg.multiplex.android.playback.AndroidDecoderSupport
import gg.multiplex.android.playback.TranscodeSessions
import gg.multiplex.core.account.FriendsClient
import gg.multiplex.core.account.PlexHomeClient
import gg.multiplex.core.account.PlexSidebarPinsClient
import gg.multiplex.core.auth.Pin
import gg.multiplex.core.auth.PlexAuth
import gg.multiplex.core.discover.WatchlistClient
import gg.multiplex.core.discovery.Discovery
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.KeptAnswers
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexJson
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.offline.OfflineConversions
import gg.multiplex.core.reach.LastVisits
import gg.multiplex.core.reach.Servers
import gg.multiplex.core.syncplay.OkHttpSyncPlayTransport
import gg.multiplex.core.together.TogetherClient
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.serialization.SerializationException
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import okhttp3.OkHttpClient
import java.io.File
import java.util.UUID
import java.util.concurrent.TimeUnit

/**
 * Stores the client identifier and plex.tv token in app-private preferences, the token sealed by
 * [TokenSeal]. Tokens are scoped to the environment they were issued by, so switching to the
 * emulator never sends a live Plex token (and vice versa).
 */
class CredentialStore(context: Context, endpoints: Endpoints) {
    private val prefs = context.getSharedPreferences("multiplex", Context.MODE_PRIVATE)
    private val tokenKey = tokenKey(endpoints)
    private val sealedKey = "sealed:$tokenKey"
    private val serverKey = "$KEY_SERVER:$tokenKey"

    /** Null when signed out, and when the saved sign-in can no longer be read. */
    var token: String?
        private set

    /** Whether a sign-in is saved that this device can no longer read. */
    val isUnreadable: Boolean get() = token == null && prefs.contains(sealedKey)

    init {
        // Pre-scoping builds stored one token whose environment is unknown; never reuse it.
        if (prefs.contains(LEGACY_TOKEN)) prefs.edit().remove(LEGACY_TOKEN).apply()
        // Older builds kept the token as it is. It stays only on a device that cannot seal it.
        val plain = prefs.getString(tokenKey, null)
        token = plain ?: prefs.getString(sealedKey, null)?.let { TokenSeal.open(sealedKey, it) }
        val sealed = plain?.let { TokenSeal.seal(sealedKey, it) }
        if (sealed != null) prefs.edit().putString(sealedKey, sealed).remove(tokenKey).apply()
    }

    val clientIdentifier: String =
        prefs.getString(KEY_CLIENT, null) ?: UUID.randomUUID().toString().also { prefs.edit().putString(KEY_CLIENT, it).apply() }

    val profileUuid: String?
        get() = prefs.getString("profile:$tokenKey", null)

    /** The PIN of a sign-in under way in the browser, in case the app is stopped meanwhile. It holds no token. */
    var pendingPin: Pin?
        get() = prefs.getString("pendingPin:$tokenKey", null)?.let { saved ->
            try {
                PlexJson.decodeFromString(Pin.serializer(), saved)
            } catch (_: SerializationException) {
                null
            }
        }
        set(value) {
            prefs.edit().putString("pendingPin:$tokenKey", value?.let { PlexJson.encodeToString(Pin.serializer(), it) }).apply()
        }

    /** The server and the viewer to name while Plex has not answered yet. */
    val serverName: String? get() = prefs.getString("serverName:$tokenKey", null)
    val userName: String? get() = prefs.getString("userName:$tokenKey", null)

    /**
     * Replace the identity atomically. An unverified token must never inherit the last profile. On a
     * device that cannot seal a token it is not saved, and lasts until the app closes.
     */
    fun saveIdentity(token: String?, profileUuid: String? = null) {
        val another = token != this.token
        this.token = token
        prefs.edit().putString("profile:$tokenKey", profileUuid).apply {
            if (!another && token != null) return@apply
            putString(sealedKey, token?.let { TokenSeal.seal(sealedKey, it) }).remove(tokenKey)
            remove("serverName:$tokenKey").remove("userName:$tokenKey")
        }.apply()
    }

    /** What opened, which the next start opens again. */
    fun saveOpened(server: VerifiedServer, userName: String) {
        prefs.edit().putString(serverKey, server.machineIdentifier).putString("serverName:$tokenKey", server.name).putString("userName:$tokenKey", userName).apply()
    }

    /** Machine identifier of the last server the user browsed; not a secret. */
    var preferredServer: String?
        get() = prefs.getString(serverKey, null)
        set(value) {
            prefs.edit().apply { if (value == null) remove(serverKey) else putString(serverKey, value) }.apply()
        }

    companion object {
        private const val KEY_CLIENT = "clientIdentifier"
        private const val KEY_SERVER = "preferredServer"
        private const val LEGACY_TOKEN = "plexToken"

        /** `plexToken:live`, or `plexToken:emulator:<origin>` for one canonical emulator origin. */
        fun tokenKey(endpoints: Endpoints): String = when (endpoints) {
            Endpoints.Live -> "$LEGACY_TOKEN:live"
            is Endpoints.Emulator -> "$LEGACY_TOKEN:emulator:${endpoints.plexTv.toHttpUrlOrNull()?.let { "${it.scheme}://${it.host}:${it.port}" } ?: endpoints.plexTv}"
        }
    }
}

/** The saved sign-in, for downloads that run while no screen is open. */
private class SavedAccount(private val credentials: CredentialStore, private val discovery: Discovery) : DownloadAccount {
    private class Found(val token: String, val servers: List<VerifiedServer>)

    @Volatile
    private var found: Found? = null

    override val profileUuid: String? get() = credentials.profileUuid.takeIf { credentials.token != null }

    override suspend fun server(machineIdentifier: String): PlexResult<VerifiedServer> {
        val token = credentials.token ?: return gone(machineIdentifier)
        val servers = found?.takeIf { it.token == token }?.servers ?: when (val answer = discovery.allServers(token)) {
            is PlexResult.Err -> return answer
            is PlexResult.Ok -> answer.value.also { found = Found(token, it) }
        }
        return servers.firstOrNull { it.machineIdentifier == machineIdentifier }?.let { PlexResult.ok(it) } ?: gone(machineIdentifier)
    }

    override fun forgetServers() {
        found = null
    }

    private fun gone(machineIdentifier: String) = PlexResult.err(PlexError.ServerUnreachable(machineIdentifier, machineIdentifier, emptyList(), "The server of this download is not on this account."))
}

/** Manual dependency graph: one OkHttp client shared by Plex calls, SyncPlay and Coil. */
class AppGraph(context: Context) {
    private val endpoints: Endpoints =
        BuildConfig.MULTIPLEX_EMULATOR_ORIGIN.takeIf { it.isNotBlank() }?.let(Endpoints::Emulator) ?: Endpoints.Live
    val credentials = CredentialStore(context, endpoints)
    val preferences = AppPreferences(context, endpoints)
    val okHttp: OkHttpClient = OkHttpClient.Builder().connectTimeout(10, TimeUnit.SECONDS).pingInterval(20, TimeUnit.SECONDS).build()
    val identity = ClientIdentity(clientIdentifier = credentials.clientIdentifier, device = Build.MODEL ?: "Android")
    val plex = PlexContext(endpoints = endpoints, identity = identity)
    private val http = PlexHttp(okHttp, identity)
    val auth = PlexAuth(plex, http)
    val discovery = Discovery(plex, http)
    val servers = Servers()

    /** Application-lifetime scope, so downloads keep going when the activity is recreated. */
    internal val appScope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
    val answers = KeptAnswers(File(context.cacheDir, "library"), appScope)
    val lastVisits = LastVisits(answers)
    val library = LibraryClient(http, servers, answers)
    val conversions = OfflineConversions(http)
    val together = TogetherClient(plex, http)
    val plexHome = PlexHomeClient(plex, http)
    val friends = FriendsClient(plex, http)
    val watchlist = WatchlistClient(plex, http)
    val sidebarPins = PlexSidebarPinsClient(plex, http)
    val syncPlayTransport = OkHttpSyncPlayTransport(okHttp)
    val transcodes = TranscodeSessions(library, appScope)
    val network = NetworkMonitor(context)
    val progress = ProgressQueueStore(File(context.filesDir, "watch-progress.json"))
    val downloads = DownloadManager(File(context.filesDir, "downloads"), okHttp, appScope, SavedAccount(credentials, discovery), network.online, conversions, AndroidDecoderSupport())
        .also { it.restore() }
    val downloadHost = DownloadHost(context, downloads, appScope)
}
