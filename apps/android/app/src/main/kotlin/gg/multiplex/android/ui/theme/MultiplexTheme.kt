package gg.multiplex.android.ui.theme

import android.provider.Settings
import androidx.compose.animation.core.AnimationSpec
import androidx.compose.animation.core.FiniteAnimationSpec
import androidx.compose.animation.core.snap
import androidx.compose.animation.core.tween
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialExpressiveTheme
import androidx.compose.material3.MotionScheme
import androidx.compose.material3.Typography
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.remember
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.em
import androidx.compose.ui.unit.sp
import gg.multiplex.tokens.MultiplexPalette
import gg.multiplex.tokens.MultiplexTier
import gg.multiplex.tokens.MultiplexTierCapabilities
import gg.multiplex.tokens.MultiplexTokens
import gg.multiplex.tokens.MultiplexTypeRole
import gg.multiplex.tokens.toColorScheme
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.ui.unit.dp
import kotlin.math.roundToInt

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

    /** Narrower than most phones, so held sideways there is little room above and below the middle. */
    val isSmallPhone: Boolean get() = minOf(width, height) < SMALL_PHONE_WIDTH
}

private val SMALL_PHONE_WIDTH = 400.dp

/**
 * Spacing derived from the tier's poster gap token, the only spacing unit the token set defines.
 * Halves and quarters keep every gap on the same grid.
 */
@Immutable
data class Spacing(val gutter: Dp) {
    val half: Dp get() = gutter / 2
    val quarter: Dp get() = gutter / 4
}

/** A phone on its side is so short that the token's share of its height would leave no gutter to speak of. */
private val MinGutter = 16.dp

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

    /** The dark palette whatever the theme: scrims and video always sit on black, as on Web. */
    val darkPalette: MultiplexPalette get() = MultiplexTokens.palette(AppTier, prefersLight = false)
    val viewport: Viewport @Composable get() = LocalMultiplex.current.viewport
    val spacing: Spacing @Composable get() = LocalMultiplex.current.spacing

    /** The viewer's text is so large that a bar no longer fits its labels side by side. */
    val largeText: Boolean @Composable get() = LocalDensity.current.fontScale > LARGE_TEXT

    /** The most a label grows in a bar that has to fit a phone's width. */
    const val LARGE_TEXT: Float = 1.3f

    val tileShape: Shape get() = RoundedCornerShape(MultiplexTokens.Primitive.TileRadiusPx.dp)
    val sheetShape: Shape get() = RoundedCornerShape(MultiplexTokens.Primitive.SheetRadiusPx.dp)

    /** Specular hairline over textPrimary: separates chrome and artwork from the canvas without a visible divider. */
    const val HAIRLINE_ALPHA: Float = 0.08f

    /** Soft selection pill over textPrimary for the active tab or navigation item. */
    const val SELECTION_ALPHA: Float = 0.12f

    /** Lift animation from tokens; snaps when the user asked for reduced motion. */
    @Composable
    fun <T> liftSpec(): AnimationSpec<T> = if (env.reducedMotion) snap() else MultiplexTokens.Motion.lift(AppTier)

    /** Fades between screens, and overlays coming and going. */
    @Composable
    fun fadeSpec(): FiniteAnimationSpec<Float> = if (env.reducedMotion) snap() else tween(MultiplexTokens.Motion.SheetMs, easing = MultiplexTokens.Motion.Easing)

    @Composable
    fun slideSpec(): FiniteAnimationSpec<IntOffset> = if (env.reducedMotion) snap() else tween(MultiplexTokens.Motion.SheetMs, easing = MultiplexTokens.Motion.Easing)
}

/**
 * One Material slot in Multiplex terms: the token [role] it scales with on expanded screens, and
 * its compact-phone proportions. Tracking and leading are authored in sp at the compact size and
 * applied as ratios, so they scale with the token size on tablets and TVs.
 */
private data class TypeSpec(
    val role: MultiplexTypeRole,
    val compactSp: Float,
    val leadingSp: Float,
    val weight: FontWeight,
    val trackingSp: Float = 0f,
    val tabular: Boolean = false,
)

/**
 * The token sizes are viewport-relative (vh of a 1080-line layout), which reads right from the
 * couch but balloons on a portrait phone: Title at 3.6vh is ~30sp on an 840dp-tall screen. Compact
 * screens use these phone proportions instead, floored at the tier's minimum text size so no
 * caption drops below the token floor (12 on Tier 1).
 */
private fun typeStyle(spec: TypeSpec, viewport: Viewport, tier: MultiplexTier): TextStyle {
    val floor = MultiplexTokens.Typography.minTextPx(AppTier).toFloat()
    val size = if (tier != AppTier) {
        // Ten-foot tiers floor text in pixels of their logical screen, so the size is found there and scaled.
        val caps = MultiplexTokens.capabilities(tier)
        viewport.logical(MultiplexTokens.Typography.size(spec.role, caps.logicalHeight.dp, tier).value.roundToInt(), caps).value
    } else if (viewport.isExpanded) {
        MultiplexTokens.Typography.size(spec.role, viewport.height, AppTier).value
    } else {
        maxOf(spec.compactSp, floor)
    }
    return TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontSize = size.sp,
        lineHeight = (size * spec.leadingSp / spec.compactSp).sp,
        fontWeight = spec.weight,
        letterSpacing = (spec.trackingSp / spec.compactSp).em,
        fontFeatureSettings = if (spec.tabular) "tnum" else null,
    )
}

internal fun tokenTypography(viewport: Viewport, tier: MultiplexTier = AppTier): Typography {
    val regular = FontWeight(MultiplexTokens.Typography.weight(tier))
    fun style(spec: TypeSpec) = typeStyle(spec, viewport, tier)
    // Hero titles and phone screen titles (Library).
    val display = style(TypeSpec(MultiplexTypeRole.Display, 28f, 34f, FontWeight.Bold, trackingSp = -0.5f))
    val headline = style(TypeSpec(MultiplexTypeRole.Title, 24f, 30f, FontWeight.SemiBold, trackingSp = -0.5f))
    return Typography(
        // PIN codes and status heroes: large, tight and tabular so digits never shift.
        displayLarge = style(TypeSpec(MultiplexTypeRole.Display, 34f, 40f, FontWeight.Bold, trackingSp = -0.4f, tabular = true)),
        displayMedium = display,
        displaySmall = display,
        headlineLarge = headline,
        headlineMedium = headline,
        headlineSmall = headline,
        // Wordmark and screen titles.
        titleLarge = style(TypeSpec(MultiplexTypeRole.Title, 20f, 24f, FontWeight.Bold, trackingSp = -0.4f)),
        // Shelf titles: Continue Watching, Movies, Anime.
        titleMedium = style(TypeSpec(MultiplexTypeRole.Title, 18f, 22f, FontWeight.SemiBold, trackingSp = -0.3f)),
        // Library tabs and compact section labels.
        titleSmall = style(TypeSpec(MultiplexTypeRole.Body, 14f, 18f, FontWeight.SemiBold, trackingSp = -0.1f)),
        bodyLarge = style(TypeSpec(MultiplexTypeRole.Body, 16f, 22f, regular)),
        bodyMedium = style(TypeSpec(MultiplexTypeRole.Caption, 14f, 20f, regular)),
        // Shelf server subtitle (Augie's Haus).
        bodySmall = style(TypeSpec(MultiplexTypeRole.Caption, 12f, 16f, regular)),
        // Poster titles.
        labelLarge = style(TypeSpec(MultiplexTypeRole.Caption, 14f, 18f, FontWeight.Medium, trackingSp = -0.1f)),
        // Poster metadata (S10 · E10, 1957): tabular so episode numbers align down a shelf.
        labelMedium = style(TypeSpec(MultiplexTypeRole.Overline, 12f, 16f, regular, tabular = true)),
        // Navigation labels.
        labelSmall = style(TypeSpec(MultiplexTypeRole.Overline, 11f, 14f, FontWeight.Medium)),
    )
}

@Composable
internal fun rememberReducedMotion(): Boolean {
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
        val env = MultiplexEnvironment(palette, caps, viewport, Spacing(maxOf(viewport.logical(caps.posterGapPx), MinGutter)), reducedMotion)
        CompositionLocalProvider(LocalMultiplex provides env) {
            MaterialExpressiveTheme(
                colorScheme = palette.toColorScheme(dark),
                motionScheme = if (reducedMotion) MotionScheme.standard() else MotionScheme.expressive(),
                typography = tokenTypography(viewport),
            ) { OnCanvas(content) }
        }
    }
}

/** Screens draw straight on the canvas rather than in a Material surface, so the content color that would bring is set here. */
@Composable
private fun OnCanvas(content: @Composable () -> Unit) = CompositionLocalProvider(LocalContentColor provides Multiplex.palette.textPrimary, content = content)

/** The dark theme for [content] in either system theme: the player's chrome sits on black letterboxing. */
@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
fun MultiplexDarkTheme(content: @Composable () -> Unit) {
    val palette = Multiplex.darkPalette
    CompositionLocalProvider(LocalMultiplex provides Multiplex.env.copy(palette = palette)) {
        MaterialExpressiveTheme(colorScheme = palette.toColorScheme(dark = true)) { OnCanvas(content) }
    }
}

/**
 * The single glass gate: Haze blur on chrome only when the tier allows blur over alpha layers
 * (the Kotlin twin of the generated Swift `Glass.isAvailable`), otherwise an opaque surface.
 */
fun glassAvailable(tier: MultiplexTier = AppTier): Boolean =
    MultiplexTokens.capabilities(tier).let { it.blur && it.alphaLayers }
