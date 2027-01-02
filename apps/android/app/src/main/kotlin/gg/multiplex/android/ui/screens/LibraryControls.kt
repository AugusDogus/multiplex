package gg.multiplex.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material.icons.filled.ArrowDownward
import androidx.compose.material.icons.filled.ArrowUpward
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.KeyboardArrowDown
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.LibraryBrowser
import gg.multiplex.android.PagedItems
import gg.multiplex.android.Remote
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.BrowseFilter
import gg.multiplex.core.media.BrowseType
import gg.multiplex.core.media.LibraryQuery

private val GlyphSize = 16.dp

/** `TV Shows ⌄  All ⌄  ↑ Title        42`: the type, the filter, the sort and the count, all from the server. A page that is one filter itself has the [sortOnly]. */
@Composable
internal fun LibraryControls(browser: LibraryBrowser, items: PagedItems, sortOnly: Boolean = false) {
    val loaded by browser.types.collectAsStateWithLifecycle()
    val query by browser.query.collectAsStateWithLifecycle()
    val listing by items.state.collectAsStateWithLifecycle()
    val types = (loaded as? Remote.Loaded)?.value.orEmpty()
    val type = types.firstOrNull { it.number == query.type } ?: types.firstOrNull { it.active } ?: types.firstOrNull()
    val spacing = Multiplex.spacing
    Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(spacing.half), Alignment.CenterVertically) {
        FlowRow(Modifier.weight(1f), Arrangement.spacedBy(spacing.half), Arrangement.spacedBy(spacing.half)) {
            if (loaded is Remote.Loading || loaded is Remote.Idle) SKELETON_PILLS.takeLast(if (sortOnly) 1 else SKELETON_PILLS.size).forEach { Skeleton(Modifier.size(it, PillHeight).clip(CircleShape)) }
            if (!sortOnly && types.size > 1 && type != null) TypeMenu(types, type) { browser.browse(query.withType(it)) }
            if (!sortOnly && type != null && type.filters.isNotEmpty()) FilterMenu(type, query, browser)
            if (type != null && type.sorts.isNotEmpty()) SortMenu(type, query) { browser.browse(it) }
        }
        listing.total?.let { Text(it.toString(), style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary) }
    }
}

private val PillHeight = 32.dp
private val SKELETON_PILLS = listOf(104.dp, 64.dp, 80.dp)

/** A quiet pill that opens a menu. [content] gets a way to close it. */
@Composable
private fun Control(label: String, description: String, leading: ImageVector? = null, trailing: ImageVector? = null, onOpen: () -> Unit = {}, content: @Composable (close: () -> Unit) -> Unit) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    var open by remember { mutableStateOf(false) }
    Box {
        Row(
            Modifier.clip(CircleShape).background(palette.surface2).border(1.dp, palette.surface4, CircleShape)
                .clickable(role = Role.DropdownList) { onOpen(); open = true }
                .semantics { contentDescription = description }
                .heightIn(min = PillHeight).padding(horizontal = spacing.half + spacing.quarter / 2),
            Arrangement.spacedBy(spacing.quarter),
            Alignment.CenterVertically,
        ) {
            if (leading != null) Icon(leading, null, Modifier.size(GlyphSize), tint = palette.textSecondary)
            Text(label, style = MaterialTheme.typography.labelLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            if (trailing != null) Icon(trailing, null, Modifier.size(GlyphSize), tint = palette.textSecondary)
        }
        DropdownMenu(open, onDismissRequest = { open = false }, shape = Multiplex.sheetShape) { content { open = false } }
    }
}

@Composable
private fun CheckItem(label: String, checked: Boolean, onClick: () -> Unit) {
    DropdownMenuItem(
        text = { Text(label) },
        onClick = onClick,
        leadingIcon = { if (checked) Icon(Icons.Default.Check, "Selected") },
    )
}

@Composable
private fun TypeMenu(types: List<BrowseType>, selected: BrowseType, onSelect: (BrowseType) -> Unit) {
    Control(selected.title, "Type: ${selected.title}", trailing = Icons.Default.KeyboardArrowDown) { close ->
        types.forEach { type -> CheckItem(type.title, type == selected) { close(); if (type != selected) onSelect(type) } }
    }
}

/** All and Unwatched, then a list of values for each filter. The values load as the menu opens, before one is chosen. */
@Composable
private fun FilterMenu(type: BrowseType, query: LibraryQuery, browser: LibraryBrowser) {
    val label = if (query.filtered) "Filtered" else "All"
    Control(label, "Filter: $label", trailing = Icons.Default.KeyboardArrowDown, onOpen = { browser.loadValues(type.choices) }) { close ->
        var chosen by remember { mutableStateOf<BrowseFilter?>(null) }
        val filter = chosen
        if (filter != null) {
            FilterValues(filter, query, browser, onBack = { chosen = null }, onDone = close)
        } else {
            CheckItem("All", !query.filtered) { close(); browser.browse(query.cleared()) }
            type.flags.forEach { flag -> CheckItem(flag.title, flag.filter in query.filters) { close(); browser.browse(query.toggle(flag)) } }
            if (type.choices.isNotEmpty()) HorizontalDivider()
            type.choices.forEach { choice ->
                DropdownMenuItem(
                    text = { Text(choice.title) },
                    onClick = { chosen = choice },
                    leadingIcon = { if (choice.filter in query.filters) Icon(Icons.Default.Check, "Selected") },
                    trailingIcon = { Icon(Icons.AutoMirrored.Filled.KeyboardArrowRight, null) },
                )
            }
        }
    }
}

@Composable
private fun FilterValues(filter: BrowseFilter, query: LibraryQuery, browser: LibraryBrowser, onBack: () -> Unit, onDone: () -> Unit) {
    val all by browser.values.collectAsStateWithLifecycle()
    LaunchedEffect(filter) { browser.loadValues(listOf(filter)) }
    DropdownMenuItem(text = { Text(filter.title) }, onClick = onBack, leadingIcon = { Icon(Icons.AutoMirrored.Filled.ArrowBack, "Back to filters") })
    HorizontalDivider()
    when (val values = all[filter.key]) {
        null, Remote.Idle, Remote.Loading -> Box(Modifier.width(Multiplex.spacing.gutter * 8).padding(Multiplex.spacing.half), contentAlignment = Alignment.Center) {
            BusySpinner(Modifier.size(GlyphSize).semantics { contentDescription = "Loading ${filter.title}" })
        }
        is Remote.Failed -> DropdownMenuItem(text = { Text("Could not load ${filter.title}. Tap to retry.") }, onClick = { browser.loadValues(listOf(filter)) })
        is Remote.Loaded -> if (values.value.isEmpty()) {
            DropdownMenuItem(text = { Text("No options") }, onClick = {}, enabled = false)
        } else {
            values.value.forEach { value -> CheckItem(value.title, query.filters[filter.filter] == value.key) { onDone(); browser.browse(query.select(filter, value)) } }
        }
    }
}

@Composable
private fun SortMenu(type: BrowseType, query: LibraryQuery, onSort: (LibraryQuery) -> Unit) {
    val title = type.sorts.firstOrNull { it.key == query.sort.attribute }?.title ?: "Title"
    val arrow = if (query.sort.descending) Icons.Default.ArrowDownward else Icons.Default.ArrowUpward
    val direction = if (query.sort.descending) "descending" else "ascending"
    Control(title, "Sort by $title, $direction", leading = arrow) { close ->
        type.sorts.forEach { sort ->
            DropdownMenuItem(
                text = { Text(sort.title) },
                onClick = { close(); onSort(query.sortBy(sort)) },
                trailingIcon = { if (sort.key == query.sort.attribute) Icon(arrow, "Sorted $direction") },
            )
        }
    }
}
