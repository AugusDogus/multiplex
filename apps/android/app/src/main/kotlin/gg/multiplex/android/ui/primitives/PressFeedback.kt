package gg.multiplex.android.ui.primitives

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.snap
import androidx.compose.animation.core.tween
import androidx.compose.foundation.interaction.InteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.graphicsLayer
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.tokens.MultiplexTokens

/**
 * Pressed scale for tactile feedback. Subtle on purpose (0.95 to 0.98 reads as "heard you"
 * without looking like a jump); the token set has no press scale yet, so it lives here.
 */
private const val PRESS_SCALE = 0.97f

/**
 * Shrinks a pressable to [PRESS_SCALE] while [interaction] is pressed, with the token lift
 * duration and ease-out curve so feedback lands on the first frame. Under reduced motion the
 * scale still confirms the press, but snaps instead of animating.
 */
@Composable
fun Modifier.pressScale(interaction: InteractionSource): Modifier {
    val pressed by interaction.collectIsPressedAsState()
    val spec = if (Multiplex.env.reducedMotion) snap() else tween<Float>(MultiplexTokens.Motion.LiftMs, easing = MultiplexTokens.Motion.Easing)
    val scale by animateFloatAsState(if (pressed) PRESS_SCALE else 1f, spec, label = "press")
    return graphicsLayer {
        scaleX = scale
        scaleY = scale
    }
}
