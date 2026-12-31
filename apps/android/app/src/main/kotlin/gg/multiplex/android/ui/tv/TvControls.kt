package gg.multiplex.android.ui.tv

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.expandHorizontally
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkHorizontally
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.Icon
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.tv.material3.Border
import androidx.tv.material3.ClickableSurfaceDefaults
import androidx.tv.material3.Surface
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.theme.Multiplex

/**
 * Anything pressed that is not artwork: it fills with the accent when focused, so it reads from
 * across a room. A busy or unavailable control keeps its focus and ignores presses.
 */
@Composable
internal fun TvPressable(
    spot: FocusSpot,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    shape: Shape = CircleShape,
    enabled: Boolean = true,
    container: Color = Multiplex.palette.surface3,
    content: Color = Multiplex.palette.textPrimary,
    border: Border = Border.None,
    interaction: MutableInteractionSource? = null,
    onLongClick: (() -> Unit)? = null,
    body: @Composable () -> Unit,
) {
    val palette = Multiplex.palette
    val source = interaction ?: remember { MutableInteractionSource() }
    val focused by source.collectIsFocusedAsState()
    val color = when {
        !enabled -> if (focused) palette.onAccent.copy(alpha = UNAVAILABLE_ALPHA) else palette.textTertiary
        focused -> palette.onAccent
        else -> content
    }
    Surface(
        onClick = { if (enabled) onClick() },
        onLongClick = onLongClick,
        modifier = modifier.focusSpot(spot.row, spot.item),
        shape = ClickableSurfaceDefaults.shape(shape),
        colors = ClickableSurfaceDefaults.colors(containerColor = container, contentColor = color, focusedContainerColor = palette.accent, focusedContentColor = color, pressedContainerColor = palette.accent, pressedContentColor = color),
        scale = ClickableSurfaceDefaults.scale(focusedScale = 1f),
        border = ClickableSurfaceDefaults.border(border = border, focusedBorder = Border.None),
        interactionSource = source,
    ) {
        CompositionLocalProvider(LocalContentColor provides color) { body() }
    }
}

private const val UNAVAILABLE_ALPHA = 0.5f

/** A labelled button. While [busy] a spinner takes its icon's place. */
@Composable
internal fun TvButton(spot: FocusSpot, label: String, onClick: () -> Unit, modifier: Modifier = Modifier, icon: ImageVector? = null, busy: Boolean = false, enabled: Boolean = true) {
    TvPressable(spot, onClick, modifier, enabled = enabled && !busy) {
        Row(Modifier.height(Tv.action).padding(horizontal = Tv.gap), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(Tv.half)) {
            if (busy) BusySpinner(Modifier.size(Tv.gap)) else if (icon != null) Icon(icon, null, Modifier.size(Tv.gap))
            Text(label, style = MaterialTheme.typography.titleSmall, maxLines = 1)
        }
    }
}

/** An action that is an icon until focused, when it says what it does. */
@Composable
internal fun TvAction(spot: FocusSpot, label: String, icon: ImageVector, onClick: () -> Unit, modifier: Modifier = Modifier, busy: Boolean = false, enabled: Boolean = true, trailing: String? = null) {
    val interaction = remember { MutableInteractionSource() }
    val focused by interaction.collectIsFocusedAsState()
    val fade = Multiplex.fadeSpec()
    TvPressable(spot, onClick, modifier.semantics { contentDescription = listOfNotNull(label, trailing).joinToString(" ") }, enabled = enabled && !busy, interaction = interaction) {
        Row(Modifier.height(Tv.action).padding(horizontal = Tv.half + Tv.quarter / 2), verticalAlignment = Alignment.CenterVertically) {
            Box(Modifier.size(Tv.gap + Tv.quarter), contentAlignment = Alignment.Center) {
                if (busy) BusySpinner(Modifier.size(Tv.gap)) else Icon(icon, null, Modifier.size(Tv.gap + Tv.quarter))
            }
            val still = Multiplex.env.reducedMotion
            AnimatedVisibility(
                focused,
                enter = if (still) fadeIn(fade) else fadeIn(fade) + expandHorizontally(),
                exit = if (still) fadeOut(fade) else fadeOut(fade) + shrinkHorizontally(),
            ) {
                Text(listOfNotNull(label, trailing).joinToString(" "), Modifier.padding(start = Tv.half, end = Tv.half), style = MaterialTheme.typography.titleSmall, maxLines = 1)
            }
        }
    }
}

/** A small choice that says what it is set to, such as a library's sort. */
@Composable
internal fun TvChip(spot: FocusSpot, label: String, onClick: () -> Unit, icon: ImageVector? = null) {
    TvPressable(spot, onClick) {
        Row(Modifier.height(Tv.tab).padding(horizontal = Tv.half + Tv.quarter), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(Tv.quarter)) {
            if (icon != null) Icon(icon, null, Modifier.size(Tv.gap - Tv.quarter))
            Text(label, style = MaterialTheme.typography.labelLarge, maxLines = 1)
        }
    }
}

/** One tab of a page: a stable key and its label. */
internal data class TvTab(val key: String, val label: String)

internal const val TABS = "tabs"

internal fun tabsRow(tabs: List<TvTab>) = FocusRow(TABS, tabs.map { it.key })

/** The pill of sibling views at the top of a page. Focusing a tab shows it, as on every Android TV. */
@Composable
internal fun TvTabs(tabs: List<TvTab>, selected: String, onSelect: (String) -> Unit, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val pad = Tv.quarter / 2
    val stroke = Tv.px(Multiplex.env.caps.minStrokePx)
    val spot = LocalTvFocus.current.current
    LaunchedEffect(spot) { if (spot?.row == TABS && spot.item != selected && tabs.any { it.key == spot.item }) onSelect(spot.item) }
    Row(
        modifier
            .widthIn(max = Multiplex.viewport.width - Tv.inset - Tv.safeX)
            .background(palette.surface1.copy(alpha = PILL_ALPHA), CircleShape)
            .horizontalScroll(rememberScrollState())
            .padding(pad),
        horizontalArrangement = Arrangement.spacedBy(pad),
    ) {
        tabs.forEach { tab ->
            val open = tab.key == selected
            TvPressable(
                FocusSpot(TABS, tab.key),
                onClick = { onSelect(tab.key) },
                container = Color.Transparent,
                content = if (open) palette.textPrimary else palette.textSecondary,
                border = if (open) Border(BorderStroke(stroke, palette.textSecondary), shape = CircleShape) else Border.None,
                modifier = Modifier.semantics { this.selected = open },
            ) {
                Box(Modifier.height(Tv.tab - pad * 2).padding(horizontal = Tv.half + Tv.quarter), contentAlignment = Alignment.Center) {
                    Text(tab.label, style = MaterialTheme.typography.labelLarge, maxLines = 1)
                }
            }
        }
    }
}

/** The ground of tabs and letters, over whatever picture is behind the page. */
internal const val PILL_ALPHA = 0.8f

/** A line of a side panel or a list. */
@Composable
internal fun TvRowItem(
    spot: FocusSpot,
    label: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    detail: String? = null,
    value: String? = null,
    enabled: Boolean = true,
    busy: Boolean = false,
    warn: Boolean = false,
    leading: (@Composable () -> Unit)? = null,
    trailing: (@Composable () -> Unit)? = null,
    onLongClick: (() -> Unit)? = null,
) {
    val palette = Multiplex.palette
    TvPressable(spot, onClick, modifier, shape = Tv.panelShape, enabled = enabled && !busy, container = Color.Transparent, content = if (warn) palette.warning else palette.textPrimary, onLongClick = onLongClick) {
        Row(Modifier.fillMaxHeight().padding(horizontal = Tv.gap - Tv.quarter), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(Tv.half + Tv.quarter)) {
            leading?.invoke()
            Column(Modifier.weight(1f)) {
                Text(label, style = MaterialTheme.typography.titleSmall, maxLines = 1, overflow = TextOverflow.Ellipsis)
                if (detail != null) Text(detail, style = MaterialTheme.typography.labelMedium, color = LocalContentColor.current.copy(alpha = DETAIL_ALPHA), maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
            if (value != null) Text(value, Modifier.widthIn(max = Tv.panel / 2), style = MaterialTheme.typography.labelLarge, color = LocalContentColor.current.copy(alpha = DETAIL_ALPHA), maxLines = 1, overflow = TextOverflow.Ellipsis)
            if (busy) BusySpinner(Modifier.size(Tv.gap)) else trailing?.invoke()
        }
    }
}

private const val DETAIL_ALPHA = 0.72f
