package gg.multiplex.core.net

/**
 * Where a client talks to. Live and Emulator share every code path; only base URLs and the
 * plain-HTTP policy differ. Plain HTTP to a media server is only allowed against the emulator.
 */
sealed interface Endpoints {
    val plexTv: String
    val together: String
    val syncplay: String
    /** `clients.plex.tv`: account settings such as the synced sidebar pins. */
    val clients: String
    /** Where the user enters the sign-in PIN. */
    val linkUrl: String
    /** Plex's own sign-in page, or null on the emulator, which has none: its PIN is approved by code. */
    val signInPage: String?
    /** `discover.provider.plex.tv`: the account's Discover Watchlist. */
    val discover: String
    /** `community.plex.tv` GraphQL endpoint (full URL), for the account's friends. */
    val communityApi: String

    data object Live : Endpoints {
        override val plexTv = "https://plex.tv"
        override val together = "https://together.plex.tv"
        override val syncplay = "wss://syncplay.plex.tv/ws"
        override val clients = "https://clients.plex.tv"
        override val linkUrl = "https://plex.tv/link"
        override val signInPage = "https://app.plex.tv/auth"
        override val discover = "https://discover.provider.plex.tv"
        override val communityApi = "https://community.plex.tv/api"
    }

    /** One local `@multiplex/emulate` origin serves plex.tv, PMS, Discover, community, Watch Together and SyncPlay. */
    data class Emulator(val origin: String) : Endpoints {
        private val base = origin.trimEnd('/')
        override val plexTv = base
        override val together = base
        override val syncplay = base.replaceFirst(Regex("^http"), "ws") + "/ws"
        override val clients = base
        override val linkUrl = "$base/link"
        override val signInPage = null
        override val discover = base
        override val communityApi = "$base/community/api"
    }

    val allowsPlainHttpServers: Boolean get() = this is Emulator
}

/** Stable client identity sent as `X-Plex-*` headers on every request. */
data class ClientIdentity(
    val clientIdentifier: String,
    val product: String = "Multiplex",
    val version: String = "2.0.0",
    val platform: String = "Android",
    val device: String = "Android",
) {
    val headers: Map<String, String>
        get() = mapOf(
            "X-Plex-Client-Identifier" to clientIdentifier,
            "X-Plex-Product" to product,
            "X-Plex-Version" to version,
            "X-Plex-Platform" to platform,
            "X-Plex-Device" to device,
            "X-Plex-Device-Name" to "$product $device",
        )
}

/** Everything a client call needs: who we are and where we talk to. */
data class PlexContext(val endpoints: Endpoints, val identity: ClientIdentity)
