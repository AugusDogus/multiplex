package gg.multiplex.android.ui.tv

import androidx.compose.foundation.focusGroup
import androidx.compose.foundation.gestures.BringIntoViewSpec
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusProperties
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.type
import kotlinx.coroutines.delay

/**
 * Carries [memory]'s answers out on real Compose focus. One of these belongs to each page, panel
 * and overlay, and lives as long as the page is on the back stack, which is what makes coming back exact.
 */
@Stable
internal class TvFocus {
    private val memory = FocusMemory()
    private val targets = mutableMapOf<FocusSpot, FocusRequester>()
    private val rowReveals = mutableMapOf<String, suspend (String) -> Unit>()
    private val columnReveals = mutableListOf<suspend (String) -> Unit>()
    private var rows: List<FocusRow>? = null

    /** Where focus is headed. It leads the real focus by a frame at most, so what describes the focused item never lags. */
    var current by mutableStateOf<FocusSpot?>(null)
        private set

    /** The element that really has focus. */
    var landed by mutableStateOf<FocusSpot?>(null)
        private set

    /** Bumps when the page changed or focus was asked to move, so [KeepFocus] checks again. */
    var version by mutableIntStateOf(0)
        private set
    internal var granting = false
        private set

    /** Reads [current] first, so whoever asks hears when it changes. */
    val atTop: Boolean get() = current == null || memory.atTop

    fun update(next: List<FocusRow>) {
        if (next == rows) return
        rows = next
        memory.update(next)
        val awaited = awaited
        if (awaited != null && next.any { it.key == awaited.row && awaited.item in it.items }) return arrive()
        current = memory.target()
        version++
    }

    /** The item [row] was left on. */
    fun itemIn(row: String): String? = memory.resume(row)?.item

    fun remember(spot: FocusSpot) = memory.remember(spot)

    /** Has [spot]'s row start there, moving focus along if it is waiting on that row and nobody has moved it. */
    fun prefer(spot: FocusSpot) {
        memory.prefer(spot)
        current = memory.target()
        version++
    }

    /** Moves focus to [spot], now or as soon as it is on screen. */
    fun go(spot: FocusSpot) {
        memory.touch()
        memory.focused(spot)
        current = memory.target()
        if (!grant(spot)) version++
    }

    /** Sends focus to [spot], which the page is about to have. */
    fun head(spot: FocusSpot) {
        awaited = spot
        if (rows?.any { it.key == spot.row && spot.item in it.items } == true) arrive()
    }

    private var awaited: FocusSpot? = null

    private fun arrive() {
        awaited?.let(::go)
        awaited = null
    }

    /** Makes [row] where [column] is entered. */
    fun lead(row: String, column: Int) = memory.lead(row, column)

    /** Begins again at the page's start, as when a category fills the grid with other titles. */
    fun restart() {
        memory.restart()
        current = memory.target()
        version++
    }

    fun top() {
        memory.top()?.let(::go)
    }

    /** Whether [direction] led somewhere. */
    fun press(direction: Direction): Boolean {
        memory.touch()
        val from = memory.target() ?: return false
        val to = memory.next(direction) ?: return false
        memory.focused(from)
        memory.leave()
        go(to)
        return true
    }

    internal fun attach(spot: FocusSpot, requester: FocusRequester) {
        targets[spot] = requester
    }

    internal fun detach(spot: FocusSpot, requester: FocusRequester) {
        if (targets[spot] === requester) targets.remove(spot)
        if (landed == spot) landed = null
    }

    internal fun landed(spot: FocusSpot) {
        landed = spot
        if (!granting && spot != current) {
            memory.focused(spot)
            current = memory.target()
        }
    }

    internal fun lost() {
        landed = null
    }

    internal fun revealRow(row: String, reveal: suspend (String) -> Unit) {
        rowReveals[row] = reveal
    }

    internal fun forgetRow(row: String, reveal: suspend (String) -> Unit) {
        if (rowReveals[row] === reveal) rowReveals.remove(row)
    }

    internal fun revealColumn(reveal: suspend (String) -> Unit) {
        columnReveals += reveal
    }

    internal fun forgetColumn(reveal: suspend (String) -> Unit) {
        columnReveals -= reveal
    }

    internal fun grant(spot: FocusSpot): Boolean {
        val requester = targets[spot] ?: return false
        granting = true
        return try {
            requester.requestFocus()
        } finally {
            granting = false
        }
    }

    /** Puts real focus where it belongs, scrolling there first when it is off screen. */
    internal suspend fun settle() {
        var tries = 0
        while (true) {
            val target = memory.target()
            if (target == null || landed == target) return
            if (grant(target)) {
                // Granted is not landed yet while the page is still settling. Without a frame in between
                // nothing on this thread could ever change that.
                withFrameNanos {}
            } else {
                columnReveals.toList().forEach { it(target.row) }
                withFrameNanos {}
                rowReveals[target.row]?.invoke(target.item)
                withFrameNanos {}
                if (grant(target)) return
            }
            // Content that is still being laid out arrives within a few frames; anything slower need not spin.
            if (++tries > QUICK_TRIES) delay(SLOW_RETRY_MS)
        }
    }

    private companion object {
        const val QUICK_TRIES = 10
        const val SLOW_RETRY_MS = 100L
    }
}

internal val LocalTvFocus = staticCompositionLocalOf<TvFocus> { error("LocalTvFocus is provided by TvFocusScope.") }

private fun directionOf(event: KeyEvent): Direction? = when (event.key) {
    Key.DirectionUp -> Direction.Up
    Key.DirectionDown -> Direction.Down
    Key.DirectionLeft -> Direction.Left
    Key.DirectionRight -> Direction.Right
    else -> null
}

/**
 * A page, panel or overlay that owns focus while [active]: exactly one of its elements has it, and
 * the directional keys move it by [rows]. [onEdge] hears a press that leads off the page. A held
 * key stops at the edge rather than running into whatever is past it.
 */
@Composable
internal fun TvFocusScope(
    focus: TvFocus,
    rows: List<FocusRow>,
    active: Boolean,
    modifier: Modifier = Modifier,
    onEdge: (Direction) -> Unit = {},
    onKey: (KeyEvent) -> Boolean = { false },
    content: @Composable BoxScope.() -> Unit,
) {
    val isActive by rememberUpdatedState(active)
    SideEffect { focus.update(rows) }
    LaunchedEffect(focus, active, focus.landed == null, focus.version) { if (active) focus.settle() }
    CompositionLocalProvider(LocalTvFocus provides focus) {
        Box(
            modifier
                .onFocusChanged { if (!it.hasFocus) focus.lost() }
                .onPreviewKeyEvent { event ->
                    if (!isActive) return@onPreviewKeyEvent false
                    if (onKey(event)) return@onPreviewKeyEvent true
                    val direction = directionOf(event) ?: return@onPreviewKeyEvent false
                    if (event.type == KeyEventType.KeyDown && !focus.press(direction) && event.nativeKeyEvent.repeatCount == 0) onEdge(direction)
                    true
                }
                .focusProperties {
                    // The system hands focus out on its own when a window or view gains it. It goes where it was left.
                    onEnter = {
                        if (!focus.granting) {
                            val target = focus.current
                            if (!isActive || target == null || !focus.grant(target)) cancelFocusChange()
                        }
                    }
                    onExit = { if (isActive) cancelFocusChange() }
                }
                .focusGroup(),
        ) { content() }
    }
}

/** Makes an element the one at [item] in [row]. Goes before whatever makes it focusable. */
@Composable
internal fun Modifier.focusSpot(row: String, item: String): Modifier {
    val focus = LocalTvFocus.current
    val requester = remember { FocusRequester() }
    val spot = FocusSpot(row, item)
    DisposableEffect(focus, spot) {
        focus.attach(spot, requester)
        onDispose { focus.detach(spot, requester) }
    }
    return focusRequester(requester).onFocusChanged { if (it.hasFocus) focus.landed(spot) }
}

/** Lets focus bring an item of [row] on screen by scrolling [state]. */
@Composable
internal fun RevealItems(row: String, items: List<String>, state: LazyListState) {
    val focus = LocalTvFocus.current
    val latest by rememberUpdatedState(items)
    DisposableEffect(focus, row, state) {
        val reveal: suspend (String) -> Unit = { item -> latest.indexOf(item).takeIf { it >= 0 }?.let { state.scrollToItem(it) } }
        focus.revealRow(row, reveal)
        onDispose { focus.forgetRow(row, reveal) }
    }
}

/** Lets focus bring a whole row on screen by scrolling [state], whose items are [rows] in order. */
@Composable
internal fun RevealRows(rows: List<String>, state: LazyListState) {
    val focus = LocalTvFocus.current
    val latest by rememberUpdatedState(rows)
    DisposableEffect(focus, state) {
        val reveal: suspend (String) -> Unit = { row -> latest.indexOf(row).takeIf { it >= 0 }?.let { state.scrollToItem(it) } }
        focus.revealColumn(reveal)
        onDispose { focus.forgetColumn(reveal) }
    }
}

/** Scrolls no further than shows the focused element, with [before] above it and [after] below. */
internal class LeastScroll(private val before: Float, private val after: Float = before) : BringIntoViewSpec {
    override fun calculateScrollDistance(offset: Float, size: Float, containerSize: Float): Float = when {
        offset < before -> offset - before
        offset + size + after > containerSize -> offset + size + after - containerSize
        else -> 0f
    }
}

/** Scrolls so the focused element always rests [start] from the leading edge: the row stays put and its content moves. */
internal class PinnedScroll(private val start: Float) : BringIntoViewSpec {
    override fun calculateScrollDistance(offset: Float, size: Float, containerSize: Float): Float = offset - start
}
