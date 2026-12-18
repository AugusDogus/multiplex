package gg.multiplex.android

import android.content.Context
import android.os.Build
import gg.multiplex.core.auth.PlexAuth
import gg.multiplex.core.discovery.Discovery
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.syncplay.OkHttpSyncPlayTransport
import gg.multiplex.core.together.TogetherClient
import okhttp3.OkHttpClient
import java.util.UUID
import java.util.concurrent.TimeUnit

/**
 * Stores the client identifier and plex.tv token in app-private preferences.
 * TODO(security): move the token to an Android Keystore-wrapped store before release.
 */
class CredentialStore(context: Context) {
    private val prefs = context.getSharedPreferences("multiplex", Context.MODE_PRIVATE)

    val clientIdentifier: String =
        prefs.getString(KEY_CLIENT, null) ?: UUID.randomUUID().toString().also { prefs.edit().putString(KEY_CLIENT, it).apply() }

    var token: String?
        get() = prefs.getString(KEY_TOKEN, null)
        set(value) {
            prefs.edit().apply { if (value == null) remove(KEY_TOKEN) else putString(KEY_TOKEN, value) }.apply()
        }

    private companion object {
        const val KEY_CLIENT = "clientIdentifier"
        const val KEY_TOKEN = "plexToken"
    }
}

/** Manual dependency graph: one OkHttp client shared by Plex calls, SyncPlay and Coil. */
class AppGraph(context: Context) {
    val credentials = CredentialStore(context)
    val okHttp: OkHttpClient = OkHttpClient.Builder().connectTimeout(10, TimeUnit.SECONDS).pingInterval(20, TimeUnit.SECONDS).build()
    val identity = ClientIdentity(clientIdentifier = credentials.clientIdentifier, device = Build.MODEL ?: "Android")
    val plex = PlexContext(
        endpoints = BuildConfig.MULTIPLEX_EMULATOR_ORIGIN.takeIf { it.isNotBlank() }?.let(Endpoints::Emulator) ?: Endpoints.Live,
        identity = identity,
    )
    private val http = PlexHttp(okHttp, identity)
    val auth = PlexAuth(plex, http)
    val discovery = Discovery(plex, http)
    val library = LibraryClient(http)
    val together = TogetherClient(plex, http)
    val syncPlayTransport = OkHttpSyncPlayTransport(okHttp)
}
