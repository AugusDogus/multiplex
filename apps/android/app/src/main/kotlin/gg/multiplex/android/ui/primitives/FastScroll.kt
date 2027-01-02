package gg.multiplex.android.ui.primitives

import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.ScrollState
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.wrapContentHeight
import androidx.compose.foundation.lazy.grid.LazyGridState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.UnfoldMore
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.semantics.ProgressBarRangeInfo
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.progressBarRangeInfo
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.setProgress
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.dp
import gg.multiplex.android.ui.theme.Multiplex
import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.roundToInt
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.filterNotNull
import kotlinx.coroutines.launch

/** A list that can be taken to any part of its length. */
@Stable
internal interface LongList {
    val isMoving: Boolean

    /** How many windows long it is. */
    val windows: Float

    /** How far along it is, 0 to 1. */
    val position: Float

    suspend fun goTo(position: Float)
}

/** A page that scrolls as a whole. */
internal class LongPage(private val state: ScrollState) : LongList {
    override val isMoving: Boolean get() = state.isScrollInProgress
    override val windows: Float get() = if (state.viewportSize == 0) 0f else 1f + state.maxValue.toFloat() / state.viewportSize
    override val position: Float get() = if (state.maxValue == 0) 0f else state.value.toFloat() / state.maxValue

    override suspend fun goTo(position: Float) {
        state.scrollTo((position * state.maxValue).roundToInt())
    }
}

/** A grid of tiles that are all as tall, under [headers] rows that go across. */
internal class LongGrid(private val state: LazyGridState, private val headers: Int) : LongList {
    private val columns: Int get() = state.layoutInfo.maxSpan.coerceAtLeast(1)
    private val lines: Int get() = headers + ceil((state.layoutInfo.totalItemsCount - headers).coerceAtLeast(0) / columns.toFloat()).toInt()

    /** How far it is from one line to the next, in px. */
    private val line: Float
        get() {
            val tiles = state.layoutInfo.visibleItemsInfo.filter { it.index >= headers }
            val (first, last) = (tiles.firstOrNull() ?: return 0f) to tiles.last()
            return if (last.row > first.row) (last.offset.y - first.offset.y).toFloat() / (last.row - first.row) else (first.size.height + state.layoutInfo.mainAxisItemSpacing).toFloat()
        }

    private val window: Float
        get() = if (line <= 0f) 0f else state.layoutInfo.run { viewportSize.height - beforeContentPadding - afterContentPadding }.coerceAtLeast(0) / line

    /** How many lines are above the window when the grid is at its end. */
    private val hidden: Float get() = (lines - window).coerceAtLeast(0f)

    private fun lineOf(index: Int): Int = if (index < headers) index else headers + (index - headers) / columns

    override val isMoving: Boolean get() = state.isScrollInProgress
    override val windows: Float get() = window.let { if (it <= 0f) 0f else lines / it }
    override val position: Float
        get() {
            // Headings between the tiles make the last lines a guess, but not the end.
            if (!state.canScrollForward && state.canScrollBackward) return 1f
            val (hidden, line) = hidden to line
            if (hidden <= 0f || line <= 0f) return 0f
            return ((lineOf(state.firstVisibleItemIndex) + state.firstVisibleItemScrollOffset / line) / hidden).coerceIn(0f, 1f)
        }

    /** The tile at the top of the window, counted without the headers. */
    val firstTile: Int get() = (state.firstVisibleItemIndex - headers).coerceAtLeast(0)

    override suspend fun goTo(position: Float) {
        if (position >= 1f) return state.scrollToItem((state.layoutInfo.totalItemsCount - 1).coerceAtLeast(0))
        val at = position * hidden
        val whole = at.toInt()
        state.scrollToItem(if (whole < headers) whole else headers + (whole - headers) * columns, ((at - whole) * line).roundToInt())
    }

    suspend fun goToTile(tile: Int) = state.scrollToItem(headers + tile / columns * columns)
}

/** A place TalkBack can step to, such as the first title under a letter. */
internal data class ListStop(val label: String, val isHere: Boolean, val go: suspend () -> Unit)

/** Whether the handle of the list is in somebody's hand, which then does not press what is under it. */
@Stable
internal class Grip {
    var isHeld by mutableStateOf(false)
}

internal val LocalGrip = staticCompositionLocalOf { Grip() }

/** A list longer than this many windows gets a handle. */
private const val LONG = 3f
private const val LINGER_MS = 1_500L

/** A finger that rests this long on the handle holds it. A shorter touch is for what is under it. */
private const val HOLD_MS = 180L

/** What a finger can take hold of, and the handle in it: at rest, and while it is held. */
private val GrabWidth = 56.dp
private val GrabHeight = 72.dp
private val RestWidth = 6.dp
private val RestHeight = 44.dp
private val HeldWidth = 36.dp
private val HeldHeight = 56.dp

/** Names the handle for TalkBack, which has it at hand at any time. */
internal const val FAST_SCROLL = "Fast scroll"

/**
 * [content] with a handle at its right edge that appears while it scrolls, for a [list] of more than a
 * few windows. Held, the handle grows and [bubble] says where the list is. It takes a finger only when
 * that stays on it or pulls it up or down: a tap is for the tile under it, and a swipe from the side
 * for the system's way back. Once held it may be anywhere, [inset] from the bars.
 */
@Composable
internal fun FastScroll(list: LongList, inset: PaddingValues, modifier: Modifier = Modifier, stops: List<ListStop> = emptyList(), bubble: () -> String? = { null }, content: @Composable () -> Unit) {
    val grip = remember { Grip() }
    val isLong by remember(list) { derivedStateOf { list.windows > LONG } }
    var isShown by remember { mutableStateOf(false) }
    var height by remember { mutableIntStateOf(0) }
    /** Where the finger wants the list to be. */
    var asked by remember { mutableFloatStateOf(0f) }
    LaunchedEffect(list) {
        snapshotFlow { isLong && (list.isMoving || grip.isHeld) }.collectLatest { moves ->
            if (!moves) delay(if (isLong) LINGER_MS else 0L)
            isShown = moves
        }
    }
    LaunchedEffect(list) { snapshotFlow { asked.takeIf { grip.isHeld } }.filterNotNull().collectLatest(list::goTo) }
    val density = LocalDensity.current
    val haptics = LocalHapticFeedback.current
    val isRtl = LocalLayoutDirection.current == LayoutDirection.Rtl
    val (top, bottom) = with(density) { inset.calculateTopPadding().toPx() to inset.calculateBottomPadding().toPx() }
    val (grabWidth, grabHeight) = with(density) { GrabWidth.toPx() to GrabHeight.toPx() }
    val room = (height - top - bottom - grabHeight).coerceAtLeast(1f)
    /** Where the top of what can be grabbed is. */
    val place = { top + (if (grip.isHeld) asked else list.position) * room }
    val currentPlace by rememberUpdatedState(place)
    val currentRoom by rememberUpdatedState(room)
    val currentTop by rememberUpdatedState(top)
    CompositionLocalProvider(LocalGrip provides grip) {
        Box(
            modifier.fillMaxSize().onSizeChanged { height = it.height }.pointerInput(list, isRtl) {
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false, pass = PointerEventPass.Initial)
                    val held = currentPlace()
                    val fromEdge = if (isRtl) down.position.x else size.width - down.position.x
                    if (!isShown || fromEdge > grabWidth || down.position.y !in held..held + grabHeight) return@awaitEachGesture
                    // Less than a list waits for before it scrolls.
                    val slop = viewConfiguration.touchSlop / 2
                    var moved = Offset.Zero
                    val isTaken = withTimeoutOrNull(HOLD_MS) {
                        var pulls: Boolean? = null
                        while (pulls == null) {
                            val change = awaitPointerEvent(PointerEventPass.Initial).changes.firstOrNull { it.id == down.id }
                            moved = change?.let { it.position - down.position } ?: Offset.Zero
                            pulls = when {
                                change == null || !change.pressed -> false
                                abs(moved.y) > slop && abs(moved.y) > abs(moved.x) -> true
                                abs(moved.x) > slop -> false
                                else -> null
                            }
                            if (pulls == true) change?.consume()
                        }
                        pulls
                    } ?: true
                    if (!isTaken) return@awaitEachGesture
                    val from = held - down.position.y
                    fun follow(y: Float) {
                        asked = ((y + from - currentTop) / currentRoom).coerceIn(0f, 1f)
                    }
                    follow(down.position.y + moved.y)
                    grip.isHeld = true
                    haptics.performHapticFeedback(HapticFeedbackType.GestureThresholdActivate)
                    try {
                        while (true) {
                            val change = awaitPointerEvent(PointerEventPass.Initial).changes.onEach { it.consume() }.firstOrNull { it.id == down.id }
                            if (change == null || !change.pressed) break
                            follow(change.position.y)
                        }
                    } finally {
                        grip.isHeld = false
                    }
                }
            },
        ) {
            content()
            if (isLong) {
                Handle(grip.isHeld, isShown, Modifier.align(Alignment.TopEnd).offset { IntOffset(0, place().roundToInt()) }, bubble)
                Steps(list, stops, Modifier.align(Alignment.TopEnd).padding(inset))
            }
        }
    }
}

@Composable
private fun Handle(isHeld: Boolean, isShown: Boolean, modifier: Modifier, bubble: () -> String?) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val alpha by animateFloatAsState(if (isShown) 1f else 0f, Multiplex.fadeSpec(), label = "handle")
    val width by animateDpAsState(if (isHeld) HeldWidth else RestWidth, Multiplex.liftSpec(), label = "handleWidth")
    val tall by animateDpAsState(if (isHeld) HeldHeight else RestHeight, Multiplex.liftSpec(), label = "handleHeight")
    Row(modifier.graphicsLayer { this.alpha = alpha }.clearAndSetSemantics {}.height(GrabHeight), Arrangement.spacedBy(spacing.gutter), Alignment.CenterVertically) {
        if (isHeld) {
            bubble()?.let {
                // Beside the finger, where the hand does not cover it.
                Box(Modifier.wrapContentHeight(unbounded = true).shadow(spacing.half, Multiplex.sheetShape).background(palette.accent, Multiplex.sheetShape), Alignment.Center) {
                    Text(it, Modifier.padding(horizontal = spacing.gutter, vertical = spacing.half), style = MaterialTheme.typography.headlineMedium, color = palette.onAccent, maxLines = 1)
                }
            }
        }
        Box(Modifier.size(GrabWidth, GrabHeight).padding(end = spacing.quarter), Alignment.CenterEnd) {
            Box(Modifier.shadow(spacing.quarter, CircleShape).size(width, tall).background(if (isHeld) palette.accent else palette.textSecondary, CircleShape), Alignment.Center) {
                if (isHeld) Icon(Icons.Default.UnfoldMore, null, tint = palette.onAccent)
            }
        }
    }
}

/** The handle for TalkBack: in the margin beside the tiles, so that none is under it. */
@Composable
private fun Steps(list: LongList, stops: List<ListStop>, modifier: Modifier) {
    val scope = rememberCoroutineScope()
    val here = stops.indexOfLast { it.isHere }.coerceAtLeast(0)
    val position by remember(list) { derivedStateOf { (list.position * STEPS).roundToInt() / STEPS.toFloat() } }
    Box(
        modifier.width(Multiplex.spacing.gutter).fillMaxHeight().semantics {
            contentDescription = FAST_SCROLL
            if (stops.size > 1) {
                stateDescription = stops[here].label
                progressBarRangeInfo = ProgressBarRangeInfo(here.toFloat(), 0f..stops.lastIndex.toFloat(), (stops.size - 2).coerceAtLeast(0))
                setProgress { to -> stops.getOrNull(to.roundToInt())?.let { scope.launch { it.go() } } != null }
            } else {
                progressBarRangeInfo = ProgressBarRangeInfo(position, 0f..1f)
                setProgress { to -> scope.launch { list.goTo(to.coerceIn(0f, 1f)) }; true }
            }
        },
    )
}

private const val STEPS = 20
