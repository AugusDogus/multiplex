package gg.multiplex.android

import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.MediaCollection
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult

/**
 * The optional shelves of one library section: its own hubs and its collections. Each source
 * fails on its own; [failures] says which did, and the library itself still shows.
 */
data class SectionExtras(val hubs: List<Hub>, val collections: List<MediaCollection>, val failures: List<PlexError>) {
    companion object {
        val Empty = SectionExtras(emptyList(), emptyList(), emptyList())

        /**
         * In-progress hubs are left out: the library's Continue Watching shelf already shows those
         * items and owns removing them.
         */
        fun of(hubs: PlexResult<List<Hub>>, collections: PlexResult<List<MediaCollection>>): SectionExtras = SectionExtras(
            hubs = (hubs as? PlexResult.Ok)?.value.orEmpty().filter { it.items.isNotEmpty() && !isInProgress(it) },
            collections = (collections as? PlexResult.Ok)?.value.orEmpty(),
            failures = listOfNotNull((hubs as? PlexResult.Err)?.error, (collections as? PlexResult.Err)?.error),
        )

        private fun isInProgress(hub: Hub): Boolean = hub.hubIdentifier?.contains(".inprogress") == true
    }
}
