package gg.multiplex.core.playback

import gg.multiplex.core.media.StreamSelection

/**
 * Ordering and server bookkeeping for audio, subtitle and quality switches of one playing item.
 *
 * Every pick and barrier (a quality change or reload) takes a monotonic [Ticket]; only the newest
 * may start a new stream. Saves (`PUT /library/parts/{id}`) record what Plex is known to hold, so
 * a failed switch can restore the server before anything re-plans. Not thread-safe: confine it to
 * one thread, as the Android `TrackSwitcher` does on the main thread.
 */
class TrackSwitchCoordinator {
    /** What Plex holds for the tracked part, as far as this session knows. */
    sealed interface ServerSelection {
        data class Confirmed(val selection: StreamSelection) : ServerSelection

        /** A save failed after it may have reached Plex, so the next transcode must re-save first. */
        data object Unknown : ServerSelection
    }

    /** One operation's place in line. */
    @JvmInline value class Ticket(val value: Long)

    /** The tracked item a save was issued for; saves landing after [track] are ignored. */
    @JvmInline value class Session(val value: Long)

    private var ticket = 0L
    private var latestPick = 0L
    private var session = 0L

    /** Null while no on-demand item is tracked. */
    var server: ServerSelection? = null
        private set

    /** Starts tracking a freshly loaded item for which the server has [selection] stored; operations in flight go stale. */
    fun track(selection: StreamSelection?) {
        session++
        ticket++
        latestPick = ticket
        server = selection?.let { ServerSelection.Confirmed(it) }
    }

    /** A track pick: newer than every operation so far, and the newest pick. */
    fun pick(): Ticket {
        ticket++
        latestPick = ticket
        return Ticket(ticket)
    }

    /** A quality change or reload: waits behind earlier picks without superseding an in-place one. */
    fun barrier(): Ticket = Ticket(++ticket)

    /** The newest ticket issued, for work that must notice anything newer. */
    fun current(): Ticket = Ticket(ticket)

    /** Nothing newer than [ticket] was issued. */
    fun isCurrent(ticket: Ticket): Boolean = ticket.value == this.ticket

    /**
     * Whether pick [ticket] must give up: a newer pick always replaces it, and a newer barrier
     * does too unless the pick switched [inPlace] without starting a stream.
     */
    fun isStale(ticket: Ticket, inPlace: Boolean): Boolean =
        ticket.value != latestPick || (ticket.value != this.ticket && !inPlace)

    fun session(): Session = Session(session)

    /** Records a save of [selection] issued in [session]: confirmed when [saved], otherwise unknown. */
    fun recordSave(session: Session, selection: StreamSelection, saved: Boolean) {
        if (session.value != this.session) return
        server = if (saved) ServerSelection.Confirmed(selection) else ServerSelection.Unknown
    }

    /** Plex is known to hold [selection], so a transcode needs no re-save first. */
    fun isConfirmed(selection: StreamSelection): Boolean = server == ServerSelection.Confirmed(selection)
}
