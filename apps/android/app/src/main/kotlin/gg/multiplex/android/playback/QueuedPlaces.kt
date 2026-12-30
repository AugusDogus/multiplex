package gg.multiplex.android.playback

/**
 * Where the titles of a queue go on from. The player is told that only for the one it starts with;
 * each of the others, such as the next chapter of a spoken book, moves to its place when it is first
 * reached. Going back to one starts it over.
 */
class QueuedPlaces {
    private val entered = mutableSetOf<String>()

    /** Where to move to in [id], which plays now. [loaded] when it opened with a new queue, at its place already. */
    fun enter(id: String, placeMs: Long, loaded: Boolean): Long? {
        if (loaded) entered.clear()
        val isFirst = entered.add(id)
        return placeMs.takeIf { isFirst && !loaded && it > 0 }
    }

    /** Where [id] will play from when the queue gets to it. */
    fun ahead(id: String, placeMs: Long): Long = if (id in entered) 0 else placeMs
}
