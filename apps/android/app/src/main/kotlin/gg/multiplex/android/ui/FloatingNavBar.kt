package gg.multiplex.android.ui

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.AnimationSpec
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.snap
import androidx.compose.animation.core.spring
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectHorizontalDragGestures
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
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
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.outlined.Search
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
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
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.DpOffset
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.dp
import androidx.compose.ui.util.lerp
import dev.chrisbanes.haze.HazeInput
import dev.chrisbanes.haze.HazeState
import dev.chrisbanes.haze.blur.HazeBlurStyle
import dev.chrisbanes.haze.blur.HazeColorEffect
import dev.chrisbanes.haze.blur.hazeBlur
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.android.ui.theme.glassAvailable
import kotlin.math.abs
import kotlin.math.roundToInt
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.launch

/** Side margin of the floating capsule, shared by the mini-player above it so their edges line up. */
internal val FloatingNavBarMargin: Dp = 20.dp

/** Gap between the mini-player and the capsule. */
internal val FloatingNavBarGap: Dp = 8.dp

private val TabHeight: Dp = 56.dp
private val CapsuleInset: Dp = 4.dp

/** Height of the capsule and the Search circle: 4 + 56 + 4. */
internal val FloatingNavBarHeight: Dp = TabHeight + CapsuleInset * 2

/** Gap between the capsule and the system navigation inset. */
internal val FloatingNavBarLift: Dp = 10.dp

/** Gap between the capsule and the detached search circle. */
private val SearchGap: Dp = 10.dp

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

/**
 * Phone navigation, as in whisp: Home and Library on a compact frosted capsule ([floatingGlass])
 * floating 10dp above the system navigation inset, 4 + 56 + 4 = 64dp tall, 20dp from each side,
 * with a matching 64dp Search circle detached 10dp to its right.
 *
 * A tab-sized pill slides between destinations on a spring, stretches a little with its speed and
 * swells under a finger. Glyphs inside the pill are filled and bright, outside outlined and dim,
 * so a glyph changes as the pill's edge passes over it. Dragging along the capsule scrubs the pill
 * and selects the destination it settles on.
 *
 * The capsule and selector began from Kyant's LiquidBottomTabs sample (Apache-2.0), via whisp.
 * whisp draws the frost with Kyant's Backdrop; its 2.0.2 AAR requires compileSdk 37.2, so this
 * uses the Haze state the top bar already samples, clipped to the same capsule.
 */
@Composable
internal fun FloatingNavBar(
    haze: HazeState,
    selected: Destination,
    onSelect: (Destination) -> Unit,
    searching: Boolean,
    onSearch: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val palette = Multiplex.palette
    val reducedMotion = Multiplex.env.reducedMotion
    val count = Destination.entries.size
    val direction = if (LocalLayoutDirection.current == LayoutDirection.Rtl) -1f else 1f
    val scope = rememberCoroutineScope()
    val currentOnSelect by rememberUpdatedState(onSelect)
    val position = remember { Animatable(selected.ordinal.toFloat()) }
    val press = remember { Animatable(0f) }
    val velocity = rememberVelocity { position.value }
    val settle: AnimationSpec<Float> = if (reducedMotion) snap() else spring(dampingRatio = 0.8f, stiffness = 400f)
    LaunchedEffect(selected) { position.animateTo(selected.ordinal.toFloat(), settle) }

    val lift = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding() + FloatingNavBarLift
    val pill = palette.textPrimary.copy(alpha = Multiplex.SELECTION_ALPHA)
    val stateLayer = palette.textPrimary

    Row(
        modifier
            .fillMaxWidth()
            .padding(start = FloatingNavBarMargin, end = FloatingNavBarMargin, bottom = lift),
        horizontalArrangement = Arrangement.spacedBy(SearchGap),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Box(Modifier.weight(1f)) {
            Box(Modifier.matchParentSize().floatingGlass(haze, CircleShape))
            Box(
                Modifier
                    .fillMaxWidth()
                    .pointerInput(reducedMotion) {
                        awaitEachGesture {
                            awaitFirstDown(requireUnconsumed = false)
                            scope.launch { press.animateTo(1f, if (reducedMotion) snap() else spring(dampingRatio = 0.6f, stiffness = 500f)) }
                            do {
                                val event = awaitPointerEvent()
                            } while (event.changes.any { it.pressed })
                            scope.launch { press.animateTo(0f, if (reducedMotion) snap() else spring(dampingRatio = 0.6f, stiffness = 300f)) }
                        }
                    }
                    .pointerInput(direction, count) {
                        val cell = size.width / count.toFloat()
                        val release = {
                            val target = Destination.entries[position.value.roundToInt().coerceIn(0, count - 1)]
                            currentOnSelect(target)
                            scope.launch { position.animateTo(target.ordinal.toFloat(), settle) }
                        }
                        detectHorizontalDragGestures(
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
                        onSelect = onSelect,
                        filled = false,
                        modifier = Modifier.drawWithContent {
                            clipPath(selectorOutline(), ClipOp.Difference) { this@drawWithContent.drawContent() }
                        },
                    )
                    // Inside the selector: filled, bright glyphs, a little larger under a finger.
                    Tabs(
                        selected = selected,
                        onSelect = null,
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
        SearchButton(haze, active = searching, onClick = onSearch)
    }
}

/**
 * Search as a detached frosted circle beside the capsule, as on iOS: the same 64dp height, frost,
 * hairline and shadow, swelling under a finger. While search is open it carries the selection
 * pill, and tapping it again closes search back to the current tab.
 */
@Composable
private fun SearchButton(haze: HazeState, active: Boolean, onClick: () -> Unit) {
    val palette = Multiplex.palette
    val reducedMotion = Multiplex.env.reducedMotion
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val swell by animateFloatAsState(
        if (pressed) SWELL else 1f,
        if (reducedMotion) snap() else spring(dampingRatio = 0.6f, stiffness = if (pressed) 500f else 300f),
        label = "searchSwell",
    )
    val pill by animateColorAsState(
        palette.textPrimary.copy(alpha = if (active) Multiplex.SELECTION_ALPHA else 0f),
        Multiplex.liftSpec(),
        label = "searchPill",
    )
    Box(
        Modifier
            .size(TabHeight + CapsuleInset * 2)
            .graphicsLayer {
                scaleX = swell
                scaleY = swell
            }
            .floatingGlass(haze, CircleShape)
            .clickable(
                interactionSource = interaction,
                indication = null,
                role = Role.Button,
                onClickLabel = if (active) "Close search" else "Open search",
                onClick = onClick,
            )
            .semantics { selected = active }
            .padding(CapsuleInset)
            .background(pill, CircleShape),
        contentAlignment = Alignment.Center,
    ) {
        Icon(
            if (active) Icons.Filled.Search else Icons.Outlined.Search,
            contentDescription = "Search",
            tint = palette.textPrimary,
            modifier = Modifier.size(26.dp),
        )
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

/**
 * Every destination in a row, all [filled] (bright, filled glyphs) or all outlined and dim.
 * A null [onSelect] draws them without taps or semantics.
 */
@Composable
private fun Tabs(
    selected: Destination,
    onSelect: ((Destination) -> Unit)?,
    filled: Boolean,
    modifier: Modifier = Modifier,
    scale: () -> Float = { 1f },
) {
    val palette = Multiplex.palette
    val color = if (filled) palette.textPrimary else palette.textSecondary
    Row(modifier.fillMaxWidth().selectableGroup()) {
        Destination.entries.forEach { d ->
            Column(
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.Center,
                modifier = Modifier
                    .weight(1f)
                    .height(TabHeight)
                    .then(
                        if (onSelect == null) {
                            Modifier
                        } else {
                            Modifier.selectable(
                                selected = d == selected,
                                onClick = { onSelect(d) },
                                role = Role.Tab,
                                interactionSource = null,
                                indication = null,
                            )
                        },
                    )
                    .graphicsLayer {
                        val s = scale()
                        scaleX = s
                        scaleY = s
                    },
            ) {
                Box(Modifier.size(28.dp), contentAlignment = Alignment.Center) {
                    Icon(if (filled) d.selectedIcon else d.icon, contentDescription = null, tint = color, modifier = Modifier.size(24.dp))
                }
                Text(d.label, style = MaterialTheme.typography.labelSmall, color = color, maxLines = 1, softWrap = false, overflow = TextOverflow.Visible)
            }
        }
    }
}
