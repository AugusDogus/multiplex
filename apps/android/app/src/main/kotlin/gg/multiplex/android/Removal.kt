package gg.multiplex.android

/** The list with the first entry matching [match] behind the one matching [after], or first where there is none. */
fun <T> List<T>.placed(match: (T) -> Boolean, after: (T) -> Boolean): List<T> {
    val (rest, taken) = Removal.take(this, match) ?: return this
    return rest.toMutableList().apply { add(rest.indexOfFirst(after) + 1, taken.item) }
}

/**
 * An entry taken out of a list before the server confirmed it, with where it was, so a refused
 * change can put it back in place.
 */
data class Removal<T>(val item: T, val index: Int) {
    /** [list] with the entry back at its old position, unless [same] finds it there already. */
    fun restore(list: List<T>, same: (T, T) -> Boolean): List<T> =
        if (list.any { same(it, item) }) list else list.toMutableList().apply { add(index.coerceIn(0, size), item) }

    companion object {
        /** The list without the first entry matching [match], and the [Removal] to undo it; null when nothing matches. */
        fun <T> take(list: List<T>, match: (T) -> Boolean): Pair<List<T>, Removal<T>>? {
            val index = list.indexOfFirst(match)
            if (index < 0) return null
            return list.filterIndexed { i, _ -> i != index } to Removal(list[index], index)
        }
    }
}
