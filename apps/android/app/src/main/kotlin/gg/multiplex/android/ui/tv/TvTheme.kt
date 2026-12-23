package gg.multiplex.android.ui.tv

import android.app.UiModeManager
import android.content.Context
import android.content.res.Configuration
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.unit.Dp
import androidx.tv.material3.darkColorScheme
import gg.multiplex.android.ui.theme.LocalMultiplex
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.android.ui.theme.MultiplexEnvironment
import gg.multiplex.android.ui.theme.Spacing
import gg.multiplex.android.ui.theme.Viewport
import gg.multiplex.android.ui.theme.rememberReducedMotion
import gg.multiplex.android.ui.theme.tokenTypography
import gg.multiplex.tokens.MultiplexPalette
import gg.multiplex.tokens.MultiplexTier
import gg.multiplex.tokens.MultiplexTokens
import gg.multiplex.tokens.toColorScheme
import androidx.tv.material3.LocalContentColor as TvLocalContentColor
import androidx.tv.material3.MaterialTheme as TvMaterialTheme

/** Televisions are the ten-foot tier: dark only, overscan safe, sized for a couch. */
internal val TvTier = MultiplexTier.Tier2

internal fun isTelevision(context: Context): Boolean =
    context.getSystemService(UiModeManager::class.java)?.currentModeType == Configuration.UI_MODE_TYPE_TELEVISION

/** The shared TV frame in this screen's units. Tokens are pixels of a 1920x1080 page, whatever the panel is. */
internal object Tv {
    @Composable
    fun px(value: Int): Dp = Multiplex.viewport.logical(value, Multiplex.env.caps)

    private val frame = MultiplexTokens.Primitive

    /** Where content starts, right of the rail. */
    val inset: Dp @Composable get() = px(frame.FrameContentInsetPx)
    val railItem: Dp @Composable get() = px(frame.FrameRailItemPx)
    val menuWidth: Dp @Composable get() = px(frame.FrameMenuWidthPx)
    val menuItem: Dp @Composable get() = px(frame.FrameMenuItemHeightPx)
    val tab: Dp @Composable get() = px(frame.FrameTabHeightPx)
    val shelfTop: Dp @Composable get() = px(frame.FrameShelfTopPx)
    val copyWidth: Dp @Composable get() = px(frame.FrameCopyMaxWidthPx)
    val still: Dp @Composable get() = px(frame.FrameStillWidthPx)
    val avatar: Dp @Composable get() = px(frame.FrameAvatarPx)
    val action: Dp @Composable get() = px(frame.FrameActionButtonPx)
    val panel: Dp @Composable get() = px(frame.FramePanelWidthPx)
    val poster: Dp @Composable get() = px(Multiplex.env.caps.posterWidth)

    /** Overscan: nothing that must be read goes closer to the edge than this. */
    val safeX: Dp @Composable get() = px(Multiplex.env.caps.safeX)
    val safeY: Dp @Composable get() = px(Multiplex.env.caps.safeY)

    val gap: Dp @Composable get() = Multiplex.spacing.gutter
    val half: Dp @Composable get() = Multiplex.spacing.half
    val quarter: Dp @Composable get() = Multiplex.spacing.quarter

    val tileShape: Shape @Composable get() = RoundedCornerShape(px(frame.TileRadiusPx))
    val panelShape: Shape @Composable get() = RoundedCornerShape(px(frame.SheetRadiusPx))
}

private fun MultiplexPalette.toTvColorScheme() = darkColorScheme(
    primary = accent,
    onPrimary = onAccent,
    primaryContainer = surface3,
    onPrimaryContainer = textPrimary,
    secondary = textSecondary,
    onSecondary = canvas,
    secondaryContainer = surface3,
    onSecondaryContainer = textPrimary,
    tertiary = textSecondary,
    onTertiary = canvas,
    background = canvas,
    onBackground = textPrimary,
    surface = surface1,
    onSurface = textPrimary,
    surfaceVariant = surface2,
    onSurfaceVariant = textSecondary,
    inverseSurface = accent,
    inverseOnSurface = onAccent,
    border = textTertiary,
    borderVariant = surface4,
    scrim = canvas,
    error = live,
    onError = onState,
)

/** The television theme: the same tokens as the phone at the ten-foot tier, for both Material libraries. */
@Composable
internal fun TvTheme(content: @Composable () -> Unit) {
    val palette = MultiplexTokens.palette(TvTier, prefersLight = false)
    val caps = MultiplexTokens.capabilities(TvTier)
    val reducedMotion = rememberReducedMotion()
    BoxWithConstraints {
        val viewport = Viewport(maxWidth, maxHeight)
        val env = MultiplexEnvironment(palette, caps, viewport, Spacing(viewport.logical(caps.posterGapPx, caps)), reducedMotion)
        CompositionLocalProvider(LocalMultiplex provides env) {
            // Shared pieces such as badges, avatars and subtitles are Material 3; what takes focus is TV Material.
            MaterialTheme(colorScheme = palette.toColorScheme(dark = true), typography = tokenTypography(viewport, TvTier)) {
                TvMaterialTheme(colorScheme = palette.toTvColorScheme()) {
                    CompositionLocalProvider(LocalContentColor provides palette.textPrimary, TvLocalContentColor provides palette.textPrimary, content = content)
                }
            }
        }
    }
}
