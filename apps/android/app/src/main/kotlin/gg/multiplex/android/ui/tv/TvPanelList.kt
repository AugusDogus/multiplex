package gg.multiplex.android.ui.tv

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.LocalBringIntoViewSpec
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material.icons.filled.Check
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.screens.Avatar
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.tokens.MultiplexTokens

/** One line of a side panel. */
internal data class PanelEntry(
    val key: String,
    val label: String,
    val detail: String? = null,
    /** What it is set to, on the right. */
    val value: String? = null,
    val icon: ImageVector? = null,
    /** A person: their name and photo. */
    val face: Pair<String, String?>? = null,
    val checked: Boolean = false,
    val opens: Boolean = false,
    val enabled: Boolean = true,
    val busy: Boolean = false,
    val warn: Boolean = false,
    /** A line under the row, which takes no focus. */
    val note: String? = null,
    /** Starts a group under this heading. */
    val heading: String? = null,
    val onClick: () -> Unit,
)

private const val PANEL_WAIT = "wait"

/**
 * The side panel: slides in from the right over the dimmed page. [note] stands in for the list
 * when there is nothing to choose, and [waiting] while it loads.
 */
@Composable
internal fun TvPanelList(
    focus: TvFocus,
    active: Boolean,
    title: String,
    entries: List<PanelEntry>,
    subtitle: String? = null,
    waiting: String? = null,
    note: String? = null,
    header: (@Composable () -> Unit)? = null,
    headerRows: List<FocusRow> = emptyList(),
) {
    val start = entries.indexOfFirst { it.checked }.coerceAtLeast(0)
    val rows = headerRows + entries.mapIndexed { index, entry -> FocusRow(entry.key, listOf(entry.key), start = headerRows.isEmpty() && index == start) } +
        if (waiting != null) listOf(FocusRow(PANEL_WAIT, listOf(PANEL_WAIT))) else emptyList()
    TvPanelFrame {
        TvFocusScope(focus, rows, active) {
            Column(Modifier.fillMaxSize().padding(horizontal = Tv.gap).padding(top = Tv.safeY * 2), verticalArrangement = Arrangement.spacedBy(Tv.gap)) {
                Column(Modifier.padding(horizontal = Tv.gap - Tv.quarter)) {
                    Text(title, style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary, maxLines = 2, overflow = TextOverflow.Ellipsis, modifier = Modifier.semantics { heading() })
                    subtitle?.let { Text(it, style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary, maxLines = 3, overflow = TextOverflow.Ellipsis) }
                }
                header?.let { Box(Modifier.padding(horizontal = Tv.gap - Tv.quarter)) { it() } }
                note?.let { Text(it, Modifier.padding(horizontal = Tv.gap - Tv.quarter), style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary) }
                if (waiting != null) {
                    TvPressable(FocusSpot(PANEL_WAIT, PANEL_WAIT), onClick = {}, Modifier.fillMaxWidth().semantics { contentDescription = waiting }, shape = Tv.panelShape, container = Multiplex.palette.surface2) {
                        Box(Modifier.fillMaxWidth().height(Tv.menuItem), contentAlignment = Alignment.Center) { BusySpinner(Modifier.size(Tv.gap)) }
                    }
                }
                Entries(entries)
            }
        }
    }
}

/** How far down the panel a focused line rests once the list is long enough to scroll. */
private const val REST_FRACTION = 0.35f

@Composable
private fun Entries(entries: List<PanelEntry>) {
    val state = rememberLazyListState()
    val palette = Multiplex.palette
    val rest = with(LocalDensity.current) { (Multiplex.viewport.height * REST_FRACTION).toPx() }
    RevealRows(entries.map { it.key }, state)
    CompositionLocalProvider(LocalBringIntoViewSpec provides remember(rest) { PinnedScroll(rest) }) {
        LazyColumn(Modifier.fillMaxSize(), state, contentPadding = PaddingValues(bottom = Tv.safeY)) {
            items(entries, key = { it.key }) { entry ->
                Column {
                    entry.heading?.let {
                        Text(it, Modifier.padding(start = Tv.gap - Tv.quarter, top = Tv.gap, bottom = Tv.half).semantics { heading() }, style = MaterialTheme.typography.labelLarge, color = palette.textSecondary)
                    }
                    TvRowItem(
                        FocusSpot(entry.key, entry.key),
                        entry.label,
                        entry.onClick,
                        Modifier.fillMaxWidth().height(if (entry.detail == null) Tv.menuItem else Tv.menuItem + Tv.half),
                        detail = entry.detail,
                        value = entry.value,
                        enabled = entry.enabled,
                        busy = entry.busy,
                        warn = entry.warn,
                        leading = when {
                            entry.icon != null -> ({ Icon(entry.icon, null, Modifier.size(Tv.gap)) })
                            entry.face != null -> ({ Avatar(entry.face.first, entry.face.second, Tv.railItem - Tv.quarter) })
                            else -> null
                        },
                        trailing = when {
                            entry.checked -> ({ Icon(Icons.Default.Check, "Selected", Modifier.size(Tv.gap)) })
                            entry.opens -> ({ Icon(Icons.AutoMirrored.Filled.KeyboardArrowRight, null, Modifier.size(Tv.gap)) })
                            else -> null
                        },
                    )
                    entry.note?.let {
                        Text(it, Modifier.padding(start = Tv.gap - Tv.quarter, end = Tv.gap - Tv.quarter, bottom = Tv.half), style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary)
                    }
                }
            }
        }
    }
}

/** The panel itself, sliding in once. What is inside it changes in place. */
@Composable
internal fun TvPanelFrame(content: @Composable () -> Unit) {
    val slide = remember { Animatable(1f) }
    val still = Multiplex.env.reducedMotion
    LaunchedEffect(Unit) { if (still) slide.snapTo(0f) else slide.animateTo(0f, tween(MultiplexTokens.Motion.SheetMs, easing = MultiplexTokens.Motion.Easing)) }
    val palette = Multiplex.palette
    Box(Modifier.fillMaxSize().graphicsLayer { alpha = 1f - slide.value }.background(palette.canvas.copy(alpha = MultiplexTokens.Primitive.SheetScrimOpacity)))
    Box(Modifier.fillMaxSize(), contentAlignment = Alignment.CenterEnd) {
        Box(
            Modifier.fillMaxHeight().width(Tv.panel)
                .graphicsLayer { translationX = slide.value * size.width }
                .background(palette.surface1),
        ) { content() }
    }
}
