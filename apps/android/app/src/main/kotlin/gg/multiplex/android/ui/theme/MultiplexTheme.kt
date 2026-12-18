package gg.multiplex.android.ui.theme

import android.provider.Settings
import androidx.compose.animation.core.AnimationSpec
import androidx.compose.animation.core.snap
import androidx.compose.foundation.background
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.MaterialExpressiveTheme
import androidx.compose.material3.MotionScheme
import androidx.compose.material3.Typography
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.remember
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.sp
import dev.chrisbanes.haze.HazeInput
import dev.chrisbanes.haze.HazeState
import dev.chrisbanes.haze.blur.hazeBlur
import dev.chrisbanes.haze.blur.materials.HazeMaterials
import gg.multiplex.tokens.MultiplexPalette
import gg.multiplex.tokens.MultiplexTier
import gg.multiplex.tokens.MultiplexTierCapabilities
import gg.multiplex.tokens.MultiplexTokens
import gg.multiplex.tokens.MultiplexTypeRole
import gg.multiplex.tokens.toColorScheme
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.ui.unit.dp

/** Phones and tablets are Tier 1: blur, alpha layers, springs, light mode. */
val AppTier = MultiplexTier.Tier1

/** Viewport-relative sizing: Multiplex tokens are expressed in vh and logical pixels. */
@Immutable
data class Viewport(val width: Dp, val height: Dp) {
    fun vh(percent: Float): Dp = height * (percent / 100f)

    /** Scales a logical-pixel token (authored against the tier's logical height) to this viewport. */
    fun logical(px: Int, caps: MultiplexTierCapabilities = MultiplexTokens.capabilities(AppTier)): Dp =
        height * (px.toFloat() / caps.logicalHeight)

    val isExpanded: Boolean get() = width >= height
}

/**
 * Spacing derived from the tier's poster gap token, the only spacing unit the token set defines.
 * Halves and quarters keep every gap on the same grid.
 */
@Immutable
data class Spacing(val gutter: Dp) {
    val half: Dp get() = gutter / 2
    val quarter: Dp get() = gutter / 4
}

@Immutable
data class MultiplexEnvironment(
    val palette: MultiplexPalette,
    val caps: MultiplexTierCapabilities,
    val viewport: Viewport,
    val spacing: Spacing,
    val reducedMotion: Boolean,
)

val LocalMultiplex = staticCompositionLocalOf<MultiplexEnvironment> {
    error("MultiplexTheme is not installed; wrap content in MultiplexTheme { }.")
}

object Multiplex {
    val env: MultiplexEnvironment @Composable get() = LocalMultiplex.current
    val palette: MultiplexPalette @Composable get() = LocalMultiplex.current.palette
    val viewport: Viewport @Composable get() = LocalMultiplex.current.viewport
    val spacing: Spacing @Composable get() = LocalMultiplex.current.spacing

    val tileShape: Shape get() = RoundedCornerShape(MultiplexTokens.Primitive.TileRadiusPx.dp)
    val sheetShape: Shape get() = RoundedCornerShape(MultiplexTokens.Primitive.SheetRadiusPx.dp)

    /** Lift animation from tokens; snaps when the user asked for reduced motion. */
    @Composable
    fun <T> liftSpec(): AnimationSpec<T> = if (env.reducedMotion) snap() else MultiplexTokens.Motion.lift(AppTier)
}

private fun typeStyle(role: MultiplexTypeRole, viewport: Viewport, weight: FontWeight): TextStyle {
    val size: TextUnit = MultiplexTokens.Typography.size(role, viewport.height, AppTier).value.sp
    return TextStyle(fontSize = size, lineHeight = size * 1.25f, fontWeight = weight)
}

private fun tokenTypography(viewport: Viewport): Typography {
    val regular = FontWeight(MultiplexTokens.Typography.weight(AppTier))
    val display = typeStyle(MultiplexTypeRole.Display, viewport, FontWeight.Bold)
    val title = typeStyle(MultiplexTypeRole.Title, viewport, FontWeight.SemiBold)
    val body = typeStyle(MultiplexTypeRole.Body, viewport, regular)
    val caption = typeStyle(MultiplexTypeRole.Caption, viewport, regular)
    val overline = typeStyle(MultiplexTypeRole.Overline, viewport, FontWeight.Medium)
    return Typography(
        displayLarge = display, displayMedium = display, displaySmall = display,
        headlineLarge = title, headlineMedium = title, headlineSmall = title,
        titleLarge = title, titleMedium = body.copy(fontWeight = FontWeight.SemiBold), titleSmall = caption.copy(fontWeight = FontWeight.SemiBold),
        bodyLarge = body, bodyMedium = caption, bodySmall = overline,
        labelLarge = caption, labelMedium = overline, labelSmall = overline,
    )
}

@Composable
private fun rememberReducedMotion(): Boolean {
    val resolver = LocalContext.current.contentResolver
    return remember(resolver) { Settings.Global.getFloat(resolver, Settings.Global.ANIMATOR_DURATION_SCALE, 1f) == 0f }
}

@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
fun MultiplexTheme(content: @Composable () -> Unit) {
    val dark = isSystemInDarkTheme()
    val palette = MultiplexTokens.palette(AppTier, prefersLight = !dark)
    val caps = MultiplexTokens.capabilities(AppTier)
    val reducedMotion = rememberReducedMotion()
    BoxWithConstraints {
        val viewport = Viewport(maxWidth, maxHeight)
        val env = MultiplexEnvironment(palette, caps, viewport, Spacing(viewport.logical(caps.posterGapPx)), reducedMotion)
        CompositionLocalProvider(LocalMultiplex provides env) {
            MaterialExpressiveTheme(
                colorScheme = palette.toColorScheme(dark),
                motionScheme = if (reducedMotion) MotionScheme.standard() else MotionScheme.expressive(),
                typography = tokenTypography(viewport),
                content = content,
            )
        }
    }
}

/**
 * The single glass gate: Haze blur on chrome only when the tier allows blur over alpha layers
 * (the Kotlin twin of the generated Swift `Glass.isAvailable`), otherwise an opaque surface.
 */
fun glassAvailable(tier: MultiplexTier = AppTier): Boolean =
    MultiplexTokens.capabilities(tier).let { it.blur && it.alphaLayers }

@Composable
fun Modifier.multiplexGlass(state: HazeState): Modifier =
    if (glassAvailable()) hazeBlur(HazeInput.Sources(state), style = HazeMaterials.thin(Multiplex.palette.surface2)) else background(Multiplex.palette.surface2)
