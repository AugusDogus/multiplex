package gg.multiplex.android

import gg.multiplex.core.account.PinnedSource
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.Section
import gg.multiplex.core.net.PlexError

/** Which library, on which server. Stable across restarts, so the last one used can reopen. */
data class LibraryRef(val machineIdentifier: String, val section: String) {
    val saved: String get() = "$machineIdentifier/$section"

    companion object {
        /** Live TV is a tuner rather than a section, so it goes by this name. */
        const val LIVE_TV = "live-tv"

        fun parse(saved: String): LibraryRef? {
            val machine = saved.substringBefore('/', "")
            val section = saved.substringAfter('/', "")
            return if (machine.isEmpty() || section.isEmpty()) null else LibraryRef(machine, section)
        }
    }
}

/** Something the Library destination can open. */
sealed interface LibrarySource {
    val title: String

    /** Where it lives, shown under its title. */
    val place: String

    data class OnServer(val server: VerifiedServer, val section: Section, val kind: MediaKind) : LibrarySource {
        override val title: String get() = section.title
        override val place: String get() = server.name
        val ref: LibraryRef get() = LibraryRef(server.machineIdentifier, if (kind == MediaKind.LiveTv) LibraryRef.LIVE_TV else section.key)

        /** Plex's sidebar entry for this library; Live TV has none it can be matched to. */
        val pin: PinnedSource? get() = if (kind == MediaKind.LiveTv) null else PinnedSource.of(server, section)
    }

    /** Copies kept on this device, which play without a server. */
    data object Downloads : LibrarySource {
        override val title = "Downloads"
        override val place = "On this device"
    }

    companion object {
        /** The libraries of one server in its own order. Live TV shows only when [hasLiveTv], since a DVR can have no channels. */
        fun of(server: VerifiedServer, sections: List<Section>, hasLiveTv: Boolean): List<OnServer> {
            val sectioned = sections.mapNotNull { section ->
                MediaKind.fromSectionType(section.type)?.takeIf { it != MediaKind.LiveTv }?.let { OnServer(server, section, it) }
            }
            val live = OnServer(server, Section(LibraryRef.LIVE_TV, "livetv", MediaKind.LiveTv.label), MediaKind.LiveTv)
            return if (hasLiveTv) sectioned + live else sectioned
        }

        /** The [libraries] pinned in Plex's synced sidebar, in pin order; pins for anything else are skipped. */
        fun pinned(libraries: List<OnServer>, pins: List<PinnedSource>): List<OnServer> =
            pins.mapNotNull { pin -> libraries.firstOrNull { it.pin?.identity == pin.identity } }.distinct()

        /** The library the Library tab opens on: the last one used, else the first pin, else the first there is. */
        fun opening(last: LibraryRef?, libraries: List<OnServer>, pins: List<PinnedSource>): OnServer? =
            libraries.firstOrNull { it.ref == last } ?: pinned(libraries, pins).firstOrNull() ?: libraries.firstOrNull()
    }
}

/** One server in the library switcher, and what is known about its libraries. */
data class ServerShelf(val id: String, val name: String, val libraries: Remote<List<LibrarySource.OnServer>>) {
    companion object {
        fun libraries(shelves: List<ServerShelf>): List<LibrarySource.OnServer> =
            shelves.flatMap { (it.libraries as? Remote.Loaded)?.value.orEmpty() }

        fun failed(id: String, name: String, error: PlexError) = ServerShelf(id, name, Remote.Failed(error))
    }
}
