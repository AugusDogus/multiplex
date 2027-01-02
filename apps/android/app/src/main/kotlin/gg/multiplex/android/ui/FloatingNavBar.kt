package gg.multiplex.android.ui

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.AnimationSpec
import androidx.compose.animation.core.snap
import androidx.compose.animation.core.spring
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectHorizontalDragGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.filled.VideoLibrary
import androidx.compose.material.icons.outlined.Home
import androidx.compose.material.icons.outlined.Search
import androidx.compose.material.icons.outlined.VideoLibrary
import androidx.compose.material3.Icon
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.draw.dropShadow
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.RoundRect
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.ClipOp
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.clipPath
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.shadow.Shadow
import androidx.compose.ui.input.pointer.AwaitPointerEventScope
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.DpOffset
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntRect
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.dp
import androidx.compose.ui.util.lerp
import androidx.compose.ui.window.Popup
import androidx.compose.ui.window.PopupPositionProvider
import dev.chrisbanes.haze.HazeInput
import dev.chrisbanes.haze.HazeState
import dev.chrisbanes.haze.blur.HazeBlurStyle
import dev.chrisbanes.haze.blur.HazeColorEffect
import dev.chrisbanes.haze.blur.hazeBlur
import gg.multiplex.android.ui.screens.Avatar
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.android.ui.theme.glassAvailable
import gg.multiplex.core.auth.PlexUser
import kotlin.math.abs
import kotlin.math.roundToInt
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull

/** Side margin of the floating capsule, shared by the mini-player above it so their edges line up. */
internal val FloatingNavBarMargin: Dp = 20.dp

/** Gap between the mini-player and the capsule. */
internal val FloatingNavBarGap: Dp = 8.dp

private val TabHeight: Dp = 56.dp
private val CapsuleInset: Dp = 4.dp

/** Height of the capsule: 4 + 56 + 4. */
internal val FloatingNavBarHeight: Dp = TabHeight + CapsuleInset * 2

/** Gap between the capsule and the system navigation inset. */
internal val FloatingNavBarLift: Dp = 10.dp

/** Thin enough to see artwork's color through the blur, dense enough to read tabs over bright posters. */
private const val TINT_ALPHA = 0.6f

/** Hairline edge, so the capsule holds its shape over pure black and bright artwork alike. */
private const val EDGE_ALPHA = 0.2f

private const val SWELL = 1.06f

/** How far each edge of the selector grows under a finger, kept inside [CapsuleInset]. */
private val SelectorSwell: Dp = 2.dp

/** How far a moving selector's ends reach out, and its long edges pull in, at full speed. */
private val SelectorStretch: Dp = 8.dp
private val SelectorSquash: Dp = 2.dp

/** Tabs per second at which the stretch is at its longest. */
private const val STRETCH_SPEED = 2f

/**
 * The selector pill over [count] equal tabs in a row of [size]. [press] (0..1) grows it by [swell]
 * and [speed] (0..1) stretches it, both by fixed distances: scaled by its width, a pill half the
 * capsule wide would poke out of the glass. Its ends never pass the row by more than [swell].
 */
internal fun selectorBounds(size: Size, count: Int, position: Float, rtl: Boolean, press: Float, speed: Float, swell: Float, stretch: Float, squash: Float): Rect {
    val cell = size.width / count
    val start = cell * position
    val left = if (rtl) size.width - start - cell else start
    val grow = swell * press
    val reach = grow + stretch * speed
    val pinch = grow - squash * speed
    return Rect(
        left = (left - reach).coerceAtLeast(-swell),
        top = 0f - pinch,
        right = (left + cell + reach).coerceAtMost(size.width + swell),
        bottom = size.height + pinch,
    )
}

/** Every item on the bar: the destinations, then You. */
internal val NavItemCount: Int = Destination.entries.size + 1

/** The destination the pill settles on when it is let go at [position]; null for You, which is a button. */
internal fun settledOn(position: Float): Destination? = Destination.entries.getOrNull(position.roundToInt().coerceIn(0, NavItemCount - 1))

/** The item under a finger at [x] on a row [width] wide. */
internal fun itemAt(x: Float, width: Float, count: Int, rtl: Boolean): Int {
    val item = (x / width * count).toInt().coerceIn(0, count - 1)
    return if (rtl) count - 1 - item else item
}

/**
 * Phone navigation, as in whisp: Home, Library, Search and You on a compact frosted capsule
 * ([floatingGlass]) floating 10dp above the system navigation inset, 4 + 56 + 4 = 64dp tall, 20dp
 * from each side.
 *
 * A tab-sized pill slides between destinations on a spring, stretches a little with its speed and
 * swells under a finger. Glyphs inside the pill are filled and bright, outside outlined and dim,
 * so a glyph changes as the pill's edge passes over it. Dragging along the capsule scrubs the pill
 * and selects the destination it settles on. You opens a drawer instead: let go over it, the pill
 * springs back to the destination that is still showing.
 *
 * The labels stop growing at [Multiplex.LARGE_TEXT], where four still fit a small phone. With larger
 * text a long press shows the item at full size, as iOS does; letting go opens it.
 *
 * The capsule and selector began from Kyant's LiquidBottomTabs sample (Apache-2.0), via whisp.
 * whisp draws the frost with Kyant's Backdrop; its 2.0.2 AAR requires compileSdk 37.2, so this
 * uses the Haze state the top bar already samples, clipped to the same capsule.
 */
@Composable
internal fun FloatingNavBar(
    haze: HazeState,
    selected: Destination,
    profile: PlexUser?,
    onSelect: (Destination) -> Unit,
    onYou: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val palette = Multiplex.palette
    val reducedMotion = Multiplex.env.reducedMotion
    val count = NavItemCount
    val direction = if (LocalLayoutDirection.current == LayoutDirection.Rtl) -1f else 1f
    val scope = rememberCoroutineScope()
    val currentOnSelect by rememberUpdatedState(onSelect)
    val currentOnYou by rememberUpdatedState(onYou)
    val currentSelected by rememberUpdatedState(selected)
    val position = remember { Animatable(selected.ordinal.toFloat()) }
    val press = remember { Animatable(0f) }
    val velocity = rememberVelocity { position.value }
    val enlarges by rememberUpdatedState(Multiplex.largeText)
    var held by remember { mutableStateOf<Int?>(null) }
    var dragging by remember { mutableStateOf(false) }
    val settle: AnimationSpec<Float> = if (reducedMotion) snap() else spring(dampingRatio = 0.8f, stiffness = 400f)
    LaunchedEffect(selected) { position.animateTo(selected.ordinal.toFloat(), settle) }

    val lift = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding() + FloatingNavBarLift
    val pill = palette.textPrimary.copy(alpha = Multiplex.SELECTION_ALPHA)
    val stateLayer = palette.textPrimary

    // Under a drag the pill says what letting go opens, not the finger.
    if (enlarges) held?.let { EnlargedItem(if (dragging) position.value.roundToInt() else it, profile) }

    Box(modifier.fillMaxWidth().padding(start = FloatingNavBarMargin, end = FloatingNavBarMargin, bottom = lift)) {
        Box(Modifier.fillMaxWidth()) {
            Box(Modifier.matchParentSize().floatingGlass(haze, CircleShape))
            Box(
                Modifier
                    .fillMaxWidth()
                    .pointerInput(reducedMotion, direction, count) {
                        awaitEachGesture {
                            var x = awaitFirstDown(requireUnconsumed = false).position.x
                            scope.launch { press.animateTo(1f, if (reducedMotion) snap() else spring(dampingRatio = 0.6f, stiffness = 500f)) }
                            suspend fun AwaitPointerEventScope.untilUp(onMove: () -> Unit = {}) {
                                do {
                                    val event = awaitPointerEvent()
                                    x = event.changes.first().position.x
                                    onMove()
                                } while (event.changes.any { it.pressed })
                            }
                            val isTap = withTimeoutOrNull(viewConfiguration.longPressTimeoutMillis) { untilUp() } != null
                            if (!isTap) {
                                val hold = { held = itemAt(x, size.width.toFloat(), count, rtl = direction < 0f) }
                                try {
                                    hold()
                                    untilUp(hold)
                                } finally {
                                    held = null
                                }
                            }
                            scope.launch { press.animateTo(0f, if (reducedMotion) snap() else spring(dampingRatio = 0.6f, stiffness = 300f)) }
                        }
                    }
                    .pointerInput(direction, count) {
                        val cell = size.width / count.toFloat()
                        val release = {
                            dragging = false
                            val target = settledOn(position.value)
                            if (target == null) currentOnYou() else currentOnSelect(target)
                            scope.launch { position.animateTo((target ?: currentSelected).ordinal.toFloat(), settle) }
                        }
                        detectHorizontalDragGestures(
                            onDragStart = { dragging = true },
                            onDragEnd = { release() },
                            onDragCancel = { release() },
                        ) { change, dx ->
                            change.consume()
                            scope.launch { position.snapTo((position.value + direction * dx / cell).coerceIn(0f, count - 1f)) }
                        }
                    }
                    .padding(CapsuleInset),
            ) {
                Box(Modifier.fillMaxWidth().height(TabHeight)) {
                    // One outline draws the pill and clips the glyphs, so they always agree. It is
                    // read only while drawing, so a swipe never recomposes or relayouts.
                    val selectorPath = remember { Path() }
                    val selectorOutline: DrawScope.() -> Path = {
                        val bounds = selectorBounds(
                            size,
                            count,
                            position.value,
                            rtl = direction < 0f,
                            press = press.value,
                            speed = (abs(velocity.value) / STRETCH_SPEED).coerceAtMost(1f),
                            swell = SelectorSwell.toPx(),
                            stretch = SelectorStretch.toPx(),
                            squash = SelectorSquash.toPx(),
                        )
                        selectorPath.reset()
                        selectorPath.addRoundRect(RoundRect(bounds, CornerRadius(bounds.height / 2f)))
                        selectorPath
                    }
                    Box(
                        Modifier.matchParentSize().drawBehind {
                            val outline = selectorOutline()
                            drawPath(outline, pill)
                            // Pressed state layer.
                            drawPath(outline, stateLayer, alpha = 0.10f * press.value)
                        },
                    )
                    // Outside the selector: outlined, dim glyphs. These carry the taps and semantics.
                    Tabs(
                        selected = selected,
                        profile = profile,
                        taps = Taps(onSelect, onYou),
                        filled = false,
                        modifier = Modifier.drawWithContent {
                            clipPath(selectorOutline(), ClipOp.Difference) { this@drawWithContent.drawContent() }
                        },
                    )
                    // Inside the selector: filled, bright glyphs, a little larger under a finger.
                    Tabs(
                        selected = selected,
                        profile = profile,
                        taps = null,
                        filled = true,
                        scale = { lerp(1f, SWELL, press.value) },
                        modifier = Modifier
                            .clearAndSetSemantics {}
                            .drawWithContent {
                                clipPath(selectorOutline(), ClipOp.Intersect) { this@drawWithContent.drawContent() }
                            },
                    )
                }
            }
        }
    }
}

/**
 * The floating chrome's frost: a 32dp Haze blur of the page under a tonal tint, Material's level-2
 * elevation shadow and a hairline edge, clipped to [shape]. Opaque surface where glass is off.
 */
@Composable
internal fun Modifier.floatingGlass(haze: HazeState, shape: Shape): Modifier {
    val palette = Multiplex.palette
    val tint = palette.surface2.copy(alpha = TINT_ALPHA)
    val edge = palette.textPrimary.copy(alpha = EDGE_ALPHA)
    val frost = remember(tint, palette.canvas) {
        HazeBlurStyle {
            blurRadius(32.dp)
            backgroundColor(palette.canvas)
            colorEffects(listOf(HazeColorEffect.tint(tint)))
        }
    }
    return if (glassAvailable()) {
        this
            .dropShadow(shape, Shadow(radius = 12.dp, color = Color.Black.copy(alpha = 0.24f), offset = DpOffset(0.dp, 3.dp)))
            .clip(shape)
            .hazeBlur(HazeInput.Sources(haze), style = frost)
            .border(1.dp, edge, shape)
    } else {
        background(palette.surface2, shape)
    }
}

/** How fast [position] moves, in tabs per second, easing back to zero when it rests. */
@Composable
private fun rememberVelocity(position: () -> Float): Animatable<Float, *> {
    val velocity = remember { Animatable(0f) }
    val currentPosition by rememberUpdatedState(position)
    LaunchedEffect(Unit) {
        var lastPosition = currentPosition()
        var lastTime = System.nanoTime()
        snapshotFlow { currentPosition() }.collectLatest { p ->
            val now = System.nanoTime()
            val seconds = (now - lastTime) / 1e9f
            if (seconds > 0f && seconds < 0.1f) velocity.snapTo(lerp(velocity.value, (p - lastPosition) / seconds, 0.5f))
            lastPosition = p
            lastTime = now
            // Wait two frames before easing back so mid-swipe frames don't churn spring coroutines.
            delay(32)
            velocity.animateTo(0f, spring(dampingRatio = 1f, stiffness = 200f))
        }
    }
    return velocity
}

/** What tapping the bar's items does. */
private class Taps(val onSelect: (Destination) -> Unit, val onYou: () -> Unit)

/**
 * Every item in a row, all [filled] (bright, filled glyphs) or all outlined and dim. Null [taps]
 * draws them without taps or semantics.
 */
@Composable
private fun Tabs(selected: Destination, profile: PlexUser?, taps: Taps?, filled: Boolean, modifier: Modifier = Modifier, scale: () -> Float = { 1f }) {
    val color = if (filled) Multiplex.palette.textPrimary else Multiplex.palette.textSecondary
    val zoom = Modifier.graphicsLayer {
        val s = scale()
        scaleX = s
        scaleY = s
    }
    Row(modifier.fillMaxWidth().selectableGroup()) {
        Destination.entries.forEach { d ->
            val tap = if (taps == null) {
                Modifier
            } else {
                Modifier.selectable(selected = d == selected, onClick = { taps.onSelect(d) }, role = Role.Tab, interactionSource = null, indication = null)
            }
            Tab(d.label, color, Modifier.weight(1f).then(tap).then(zoom)) { DestinationIcon(d, filled, color) }
        }
        val you = if (taps == null) {
            Modifier
        } else {
            Modifier.clickable(interactionSource = null, indication = null, role = Role.Button, onClickLabel = "Open your account", onClick = taps.onYou)
        }
        Tab(YOU, color, Modifier.weight(1f).then(you).then(zoom)) { Avatar(profile?.title.orEmpty(), profile?.thumb, NavIconSize) }
    }
}

@Composable
private fun Tab(label: String, color: Color, modifier: Modifier, icon: @Composable () -> Unit) {
    Column(modifier.height(TabHeight), horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
        Box(Modifier.size(28.dp), contentAlignment = Alignment.Center) { icon() }
        CappedText { Text(label, style = MaterialTheme.typography.labelSmall, color = color, maxLines = 1, softWrap = false, overflow = TextOverflow.Visible) }
    }
}

/** Text that stops growing at [Multiplex.LARGE_TEXT]. */
@Composable
internal fun CappedText(content: @Composable () -> Unit) {
    val density = LocalDensity.current
    CompositionLocalProvider(LocalDensity provides if (Multiplex.largeText) Density(density.density, Multiplex.LARGE_TEXT) else density, content)
}

/** The [item] under a finger, in the middle of the screen at the viewer's own text size. */
@Composable
private fun EnlargedItem(item: Int, profile: PlexUser?) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val destination = Destination.entries.getOrNull(item)
    Popup(CenteredInWindow) {
        Column(
            Modifier.clip(Multiplex.sheetShape).background(palette.surface3).padding(spacing.gutter * 2).clearAndSetSemantics {},
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(spacing.half),
        ) {
            if (destination == null) {
                Avatar(profile?.title.orEmpty(), profile?.thumb, EnlargedIconSize)
            } else {
                DestinationIcon(destination, filled = true, tint = palette.textPrimary, size = EnlargedIconSize)
            }
            Text(destination?.label ?: YOU, style = MaterialTheme.typography.titleLarge, color = palette.textPrimary, maxLines = 1)
        }
    }
}

private val EnlargedIconSize = 64.dp

private object CenteredInWindow : PopupPositionProvider {
    override fun calculatePosition(anchorBounds: IntRect, windowSize: IntSize, layoutDirection: LayoutDirection, popupContentSize: IntSize): IntOffset =
        IntOffset((windowSize.width - popupContentSize.width) / 2, (windowSize.height - popupContentSize.height) / 2)
}

internal val NavIconSize = 24.dp

/** Outlined at rest and [filled] when active, so the active glyph reads at a glance. */
@Composable
internal fun DestinationIcon(destination: Destination, filled: Boolean, tint: Color = LocalContentColor.current, size: Dp = NavIconSize) {
    val glyph = when (destination) {
        Destination.Home -> if (filled) Icons.Filled.Home else Icons.Outlined.Home
        Destination.Library -> if (filled) Icons.Filled.VideoLibrary else Icons.Outlined.VideoLibrary
        Destination.Search -> if (filled) Icons.Filled.Search else Icons.Outlined.Search
    }
    Icon(glyph, null, Modifier.size(size), tint)
}
