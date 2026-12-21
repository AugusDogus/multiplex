package gg.multiplex.android.ui

import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.KeyboardArrowDown
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import dev.chrisbanes.haze.HazeState
import gg.multiplex.android.ui.primitives.MultiplexLogo
import gg.multiplex.android.ui.primitives.pressScale
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.android.ui.theme.multiplexGlass

/** Height of the phone top bar's row, under the status bar. */
private val BarHeight: Dp = 56.dp

private val LogoSize: Dp = 26.dp

/** The `⌘` mark's soft canvas halo: its diameter relative to the mark, and its center strength. */
private const val LOGO_HALO_SCALE = 2.6f
private const val LOGO_HALO_ALPHA = 0.55f
private val PillHeight: Dp = 40.dp
private val PillMaxWidth: Dp = 220.dp

/**
 * Phone top chrome, matching iOS: the `⌘` mark on Home or the tab's title on Library and Rooms,
 * and one frosted server pill that opens the server and profile switcher. [glassAlpha] fades the
 * bar's canvas glass in, so on Home it starts clear over the hero and frosts once scrolled past
 * it. [below] hosts a strip under the bar (the Library tabs) on the same glass.
 */
@Composable
internal fun PhoneTopChrome(
    destination: Destination,
    serverName: String,
    haze: HazeState,
    glassAlpha: () -> Float,
    onAccount: () -> Unit,
    modifier: Modifier = Modifier,
    below: @Composable () -> Unit = {},
) {
    val spacing = Multiplex.spacing
    val palette = Multiplex.palette
    Box(modifier.fillMaxWidth()) {
        Box(Modifier.matchParentSize().graphicsLayer { alpha = glassAlpha() }.multiplexGlass(haze))
        Column(Modifier.fillMaxWidth().statusBarsPadding()) {
            Row(
                Modifier.fillMaxWidth().height(BarHeight).padding(horizontal = spacing.gutter),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically,
            ) {
                if (destination == Destination.Home) {
                    val halo = palette.canvas
                    MultiplexLogo(
                        size = LogoSize,
                        tint = palette.textPrimary,
                        // Localized contrast over bright hero art, drawn past the mark's bounds without
                        // moving it; fades out as the bar frosts.
                        modifier = Modifier.drawBehind {
                            val radius = size.minDimension * LOGO_HALO_SCALE / 2
                            val fade = 1f - glassAlpha()
                            drawCircle(
                                Brush.radialGradient(0f to halo.copy(alpha = LOGO_HALO_ALPHA * fade), 1f to halo.copy(alpha = 0f), center = center, radius = radius),
                                radius = radius,
                            )
                        },
                    )
                } else {
                    Text(
                        destination.label,
                        style = MaterialTheme.typography.displaySmall,
                        color = palette.textPrimary,
                        maxLines = 1,
                        modifier = Modifier.semantics { heading() },
                    )
                }
                ServerPill(serverName, haze, onAccount)
            }
            below()
        }
    }
}

/** `Augie's Haus ⌄`: the current server on floating glass; one tap to switch server or profile, or sign out. */
@Composable
private fun ServerPill(serverName: String, haze: HazeState, onClick: () -> Unit) {
    val spacing = Multiplex.spacing
    val palette = Multiplex.palette
    val interaction = remember { MutableInteractionSource() }
    Row(
        Modifier
            .pressScale(interaction)
            .height(PillHeight)
            .widthIn(max = PillMaxWidth)
            .floatingGlass(haze, CircleShape)
            .clickable(interactionSource = interaction, indication = null, role = Role.Button, onClickLabel = "Switch server or profile", onClick = onClick)
            .padding(start = spacing.gutter, end = spacing.half + spacing.quarter),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(spacing.quarter),
    ) {
        Text(
            serverName,
            style = MaterialTheme.typography.bodyLarge,
            color = palette.textPrimary,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f, fill = false),
        )
        Icon(Icons.Default.KeyboardArrowDown, contentDescription = null, tint = palette.textPrimary, modifier = Modifier.size(20.dp))
    }
}
