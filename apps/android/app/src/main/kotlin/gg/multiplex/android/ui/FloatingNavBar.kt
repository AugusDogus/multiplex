package gg.multiplex.android.ui

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.AnimationSpec
import androidx.compose.animation.core.snap
import androidx.compose.animation.core.spring
import androidx.compose.foundation.background
import androidx.compose.foundation.border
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
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.snapshotFlow
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.dropShadow
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.RoundRect
import androidx.compose.ui.graphics.ClipOp
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.clipPath
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.shadow.Shadow
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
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
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.launch
import kotlin.math.abs
import kotlin.math.roundToInt

/** Side margin of the floating capsule, shared by the mini-player above it so their edges line up. */
internal val FloatingNavBarMargin: Dp = 20.dp

/** Gap between the mini-player and the capsule. */
internal val FloatingNavBarGap: Dp = 8.dp

private val TabHeight: Dp = 56.dp
private val CapsuleInset: Dp = 4.dp
private val Lift: Dp = 10.dp

/** Thin enough to see artwork's color through the blur, dense enough to read tabs over bright posters. */
private const val TINT_ALPHA = 0.6f

/** Hairline edge, so the capsule holds its shape over pure black and bright artwork alike. */
private const val EDGE_ALPHA = 0.2f

private const val SWELL = 1.06f

/**
 * Phone navigation, as in whisp: Home, Libraries and Rooms on a compact frosted capsule (a 32dp
 * Haze blur of the page under a tonal tint, an elevation shadow and a hairline edge) floating 10dp
 * above the system navigation inset: 4 + 56 + 4 = 64dp tall, 20dp from each side.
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

    val selectorScaleX = { lerp(1f, SWELL, press.value) * (1f + (abs(velocity.value) * 0.08f).coerceAtMost(0.16f)) }
    val selectorScaleY = { lerp(1f, SWELL, press.value) * (1f - (abs(velocity.value) * 0.04f).coerceAtMost(0.08f)) }
    val lift = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding() + Lift
    val tint = palette.surface2.copy(alpha = TINT_ALPHA)
    val edge = palette.textPrimary.copy(alpha = EDGE_ALPHA)
    val pill = palette.textPrimary.copy(alpha = Multiplex.SELECTION_ALPHA)
    val stateLayer = palette.textPrimary
    val frost = remember(tint, palette.canvas) {
        HazeBlurStyle {
            blurRadius(32.dp)
            backgroundColor(palette.canvas)
            colorEffects(listOf(HazeColorEffect.tint(tint)))
        }
    }

    Box(
        modifier
            .fillMaxWidth()
            .padding(start = FloatingNavBarMargin, end = FloatingNavBarMargin, bottom = lift),
    ) {
        Box(
            Modifier
                .matchParentSize()
                .then(
                    if (glassAvailable()) {
                        Modifier
                            // Material's level-2 elevation.
                            .dropShadow(CircleShape, Shadow(radius = 12.dp, color = Color.Black.copy(alpha = 0.24f), offset = DpOffset(0.dp, 3.dp)))
                            .clip(CircleShape)
                            .hazeBlur(HazeInput.Sources(haze), style = frost)
                            .border(1.dp, edge, CircleShape)
                    } else {
                        Modifier.background(palette.surface2, CircleShape)
                    },
                ),
        )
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
                // The selector's outline, scaled about its centre as the selector is.
                val selectorPath = remember { Path() }
                val selectorOutline = { width: Float, height: Float ->
                    val cellPx = width / count
                    val center = cellPx * (position.value + 0.5f)
                    val cx = if (direction < 0f) width - center else center
                    val cy = height / 2f
                    val w = cellPx * selectorScaleX()
                    val h = height * selectorScaleY()
                    selectorPath.reset()
                    selectorPath.addRoundRect(RoundRect(cx - w / 2f, cy - h / 2f, cx + w / 2f, cy + h / 2f, CornerRadius(h / 2f)))
                    selectorPath
                }
                // Sized to one tab and slid in the graphics layer, so a swipe never relayouts.
                Box(
                    Modifier
                        .fillMaxWidth(1f / count)
                        .height(TabHeight)
                        .graphicsLayer {
                            translationX = direction * size.width * position.value
                            scaleX = selectorScaleX()
                            scaleY = selectorScaleY()
                        }
                        .drawBehind {
                            val r = CornerRadius(size.height / 2f)
                            drawRoundRect(pill, cornerRadius = r)
                            // Pressed state layer.
                            drawRoundRect(stateLayer, cornerRadius = r, alpha = 0.10f * press.value)
                        },
                )
                // Outside the selector: outlined, dim glyphs. These carry the taps and semantics.
                Tabs(
                    selected = selected,
                    onSelect = onSelect,
                    filled = false,
                    modifier = Modifier.drawWithContent {
                        clipPath(selectorOutline(size.width, size.height), ClipOp.Difference) { this@drawWithContent.drawContent() }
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
                            clipPath(selectorOutline(size.width, size.height), ClipOp.Intersect) { this@drawWithContent.drawContent() }
                        },
                )
            }
        }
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
