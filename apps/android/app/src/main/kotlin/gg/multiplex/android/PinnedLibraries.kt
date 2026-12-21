package gg.multiplex.android

import gg.multiplex.core.account.PinnedSource
import gg.multiplex.core.account.SidebarPins

/** One Pin or Unpin tap: the library and whether it should end up pinned. */
data class PinChange(val source: PinnedSource, val pinned: Boolean)

/**
 * Plex's synced sidebar pins as the UI shows them: the pins Plex last confirmed, with taps still
 * being saved applied on top in tap order. A saved tap folds into [saved]; a failed one is dropped,
 * which rolls the library back to where Plex has it without disturbing other pending taps.
 */
data class PinnedLibraries(val saved: SidebarPins, val pending: List<PinChange> = emptyList()) {
    val visible: SidebarPins get() = pending.fold(saved) { pins, change -> pins.setPinned(change.source, change.pinned) }

    /** Pins in Plex's order, across every server and provider. */
    val sources: List<PinnedSource> get() = visible.pinned

    fun isPinned(identity: PinnedSource.Identity): Boolean = visible.isPinned(identity)

    fun isSaving(identity: PinnedSource.Identity): Boolean = pending.any { it.source.identity == identity }

    /** The tap that flips [source]; null while a tap on it is still saving. */
    fun toggle(source: PinnedSource): PinChange? =
        if (isSaving(source.identity)) null else PinChange(source, !isPinned(source.identity))

    fun request(change: PinChange): PinnedLibraries = copy(pending = pending + change)

    /** Plex stored [change]; [result] is what it saved, newer than [saved]. */
    fun confirm(change: PinChange, result: SidebarPins): PinnedLibraries = PinnedLibraries(result, pending - change)

    fun fail(change: PinChange): PinnedLibraries = copy(pending = pending - change)

    companion object {
        val None = PinnedLibraries(SidebarPins.Empty)
    }
}
