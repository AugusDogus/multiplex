package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Box
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.RemoveDone
import androidx.compose.material.icons.filled.VisibilityOff
import androidx.compose.material.icons.outlined.CheckCircle
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Icon
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.graphics.vector.ImageVector
import gg.multiplex.android.ui.primitives.ButtonLabel
import gg.multiplex.core.media.MediaItem
import kotlinx.coroutines.launch

const val MARK_WATCHED = "Mark Watched"
const val MARK_UNWATCHED = "Mark Unwatched"
const val REMOVE_FROM_CONTINUE_WATCHING = "Remove from Continue Watching"

/** Which watch-state actions apply to an item: partially watched items offer both. */
data class WatchedActions(val markWatched: Boolean, val markUnwatched: Boolean) {
    val any: Boolean get() = markWatched || markUnwatched

    companion object {
        val None = WatchedActions(markWatched = false, markUnwatched = false)
        private val WATCHABLE_TYPES = setOf("movie", "episode", "track", "clip", "show", "season", "album", "artist")

        fun canMark(item: MediaItem): Boolean = item.type in WATCHABLE_TYPES

        fun of(item: MediaItem): WatchedActions =
            if (canMark(item)) WatchedActions(markWatched = !item.isWatched, markUnwatched = item.hasWatchProgress) else None

        /** A show in terms of its loaded [children], which are newer than the show's own counts. */
        fun ofAll(children: List<MediaItem>): WatchedActions =
            WatchedActions(markWatched = children.any { !it.isWatched }, markUnwatched = children.any { it.hasWatchProgress })
    }
}

private fun iconFor(watched: Boolean): ImageVector = if (watched) Icons.Outlined.CheckCircle else Icons.Default.RemoveDone

/**
 * Mark Watched and Mark Unwatched buttons; partially watched items render both. The tapped one
 * spins and both wait until [onSetWatched] settles. The caller owns the state that [actions] reads.
 */
@Composable
fun WatchedActionButtons(ratingKey: String, actions: WatchedActions, onSetWatched: suspend (Boolean) -> Unit) {
    var saving by remember(ratingKey) { mutableStateOf<Boolean?>(null) }
    val scope = rememberCoroutineScope()

    @Composable
    fun Action(label: String, watched: Boolean) {
        OutlinedButton(
            enabled = saving == null,
            onClick = {
                saving = watched
                scope.launch {
                    onSetWatched(watched)
                    saving = null
                }
            },
        ) { ButtonLabel(label, iconFor(watched), busy = saving == watched) }
    }
    if (actions.markWatched) Action(MARK_WATCHED, watched = true)
    if (actions.markUnwatched) Action(MARK_UNWATCHED, watched = false)
}

/** One named action in a menu. */
@Composable
internal fun MenuAction(label: String, icon: ImageVector, onClick: () -> Unit) {
    DropdownMenuItem(text = { Text(label) }, leadingIcon = { Icon(icon, null) }, onClick = onClick)
}

/** The same actions as menu entries. */
@Composable
internal fun WatchedMenuActions(actions: WatchedActions, onSetWatched: (Boolean) -> Unit) {
    if (actions.markWatched) MenuAction(MARK_WATCHED, iconFor(watched = true)) { onSetWatched(true) }
    if (actions.markUnwatched) MenuAction(MARK_UNWATCHED, iconFor(watched = false)) { onSetWatched(false) }
}

@Composable
internal fun RemoveFromContinueWatchingAction(onRemove: () -> Unit) =
    MenuAction(REMOVE_FROM_CONTINUE_WATCHING, Icons.Default.VisibilityOff, onRemove)

/** The same actions as a menu, with Remove from Continue Watching where [onRemove] applies. */
@Composable
fun WatchedMenu(expanded: Boolean, actions: WatchedActions, onDismiss: () -> Unit, onSetWatched: (Boolean) -> Unit, onRemove: (() -> Unit)? = null) {
    DropdownMenu(expanded = expanded, onDismissRequest = onDismiss) {
        WatchedMenuActions(actions) { onDismiss(); onSetWatched(it) }
        if (onRemove != null) RemoveFromContinueWatchingAction { onDismiss(); onRemove() }
    }
}

/** Names the long press for TalkBack: it opens a menu rather than acting. */
const val MORE_ACTIONS = "Show more actions"

/** Anchors [WatchedMenu] to a tile. [tile] gets its long-press handler, or null when the item has no actions. */
@Composable
fun WatchedMenuBox(item: MediaItem, onSetWatched: (MediaItem, Boolean) -> Unit, onRemove: (() -> Unit)? = null, tile: @Composable (onLongClick: (() -> Unit)?) -> Unit) {
    val actions = WatchedActions.of(item)
    var open by remember(item.ratingKey) { mutableStateOf(false) }
    Box {
        tile(if (actions.any || onRemove != null) ({ open = true }) else null)
        WatchedMenu(open, actions, onDismiss = { open = false }, onSetWatched = { onSetWatched(item, it) }, onRemove = onRemove)
    }
}
