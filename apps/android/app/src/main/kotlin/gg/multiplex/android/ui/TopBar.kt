package gg.multiplex.android.ui

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material.icons.filled.KeyboardArrowDown
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import gg.multiplex.android.LibrarySource
import gg.multiplex.android.ui.primitives.MultiplexLogo
import gg.multiplex.android.ui.theme.Multiplex

/** Height of the top bar's row, under the status bar. Large text makes it taller. */
private val BarHeight: Dp = 60.dp
private val LogoSize: Dp = 22.dp
private val HairlineHeight = 1.dp
private const val HAIRLINE_ALPHA = 0.1f

/** One step of the path to a page. The last one is the page itself and leads nowhere. */
internal data class Crumb(val label: String, val onClick: (() -> Unit)? = null)

/**
 * The top bar over every screen, with a hairline under it. [clear] fades it out while a page's
 * artwork is behind it.
 */
@Composable
internal fun TopBar(clear: Boolean, modifier: Modifier = Modifier, content: @Composable () -> Unit) {
    val palette = Multiplex.palette
    val shown by animateFloatAsState(if (clear) 0f else 1f, Multiplex.liftSpec(), label = "topBar")
    Column(modifier.fillMaxWidth().drawBehind { drawRect(palette.canvas, alpha = shown.coerceIn(0f, 1f)) }.statusBarsPadding()) {
        Box(Modifier.fillMaxWidth().heightIn(min = BarHeight), contentAlignment = Alignment.CenterStart) { content() }
        Box(Modifier.fillMaxWidth().height(HairlineHeight).drawBehind { drawRect(palette.textPrimary, alpha = HAIRLINE_ALPHA * shown.coerceIn(0f, 1f)) })
    }
}

/** The mark and name on Home. */
@Composable
internal fun Wordmark() {
    val palette = Multiplex.palette
    Row(
        Modifier.padding(horizontal = Multiplex.spacing.gutter),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.half),
    ) {
        MultiplexLogo(size = LogoSize, tint = palette.textPrimary, contentDescription = null)
        Text("Multiplex", style = MaterialTheme.typography.titleMedium, color = palette.textPrimary, modifier = Modifier.semantics { heading() })
    }
}

@Composable
internal fun BarTitle(title: String) {
    Text(
        title,
        style = MaterialTheme.typography.bodyLarge,
        color = Multiplex.palette.textPrimary,
        maxLines = 1,
        overflow = TextOverflow.Ellipsis,
        modifier = Modifier.padding(horizontal = Multiplex.spacing.gutter).semantics { heading() },
    )
}

/** `Movies › First Light`. A long path scrolls and starts at its end, where the page is named. */
@Composable
internal fun Breadcrumbs(crumbs: List<Crumb>) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val scroll = rememberScrollState()
    LaunchedEffect(crumbs.map { it.label }, scroll.maxValue) { scroll.scrollTo(scroll.maxValue) }
    Row(
        Modifier.horizontalScroll(scroll).padding(horizontal = spacing.half),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        crumbs.forEachIndexed { index, crumb ->
            if (index > 0) Icon(Icons.AutoMirrored.Filled.KeyboardArrowRight, null, Modifier.size(spacing.gutter), tint = palette.textSecondary)
            Text(
                crumb.label,
                style = MaterialTheme.typography.bodyMedium,
                color = if (crumb.onClick == null) palette.textPrimary else palette.textSecondary,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                modifier = Modifier
                    .widthIn(max = Multiplex.viewport.width * MAX_CRUMB_FRACTION)
                    .clip(Multiplex.tileShape)
                    .then(if (crumb.onClick == null) Modifier else Modifier.clickable(role = Role.Button, onClick = crumb.onClick))
                    .padding(horizontal = spacing.half, vertical = spacing.half + spacing.quarter / 2),
            )
        }
    }
}

private const val MAX_CRUMB_FRACTION = 0.6f

/** The open library's name and server, which open the switcher. */
@Composable
internal fun LibraryTitle(source: LibrarySource, onClick: () -> Unit, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Row(
        modifier
            .clip(Multiplex.tileShape)
            .clickable(role = Role.DropdownList, onClickLabel = "Switch library", onClick = onClick)
            .padding(horizontal = spacing.half, vertical = spacing.quarter),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(spacing.quarter),
    ) {
        Column(Modifier.weight(1f, fill = false)) {
            Text(source.title, style = MaterialTheme.typography.titleMedium, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            Text(source.place, style = MaterialTheme.typography.bodySmall, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
        Icon(Icons.Default.KeyboardArrowDown, null, Modifier.size(spacing.gutter), tint = palette.textSecondary)
    }
}
