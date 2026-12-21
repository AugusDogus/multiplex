package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import gg.multiplex.android.ui.theme.Multiplex

/** Titled horizontal row of tiles; the gutter matches the tier's poster gap token. */
@Composable
fun <T> MultiplexShelf(
    title: String,
    items: List<T>,
    key: (T) -> Any,
    modifier: Modifier = Modifier,
    subtitle: String? = null,
    onHeaderClick: (() -> Unit)? = null,
    tile: @Composable (T) -> Unit,
) {
    if (items.isEmpty()) return
    val spacing = Multiplex.spacing
    Column(modifier, verticalArrangement = Arrangement.spacedBy(spacing.half)) {
        Column(
            modifier = Modifier
                .then(if (onHeaderClick != null) Modifier.clickable(onClick = onHeaderClick) else Modifier)
                .padding(horizontal = spacing.gutter),
            verticalArrangement = Arrangement.spacedBy(spacing.quarter / 2),
        ) {
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(spacing.quarter),
            ) {
                Text(
                    title,
                    style = MaterialTheme.typography.titleMedium,
                    color = Multiplex.palette.textPrimary,
                )
                if (onHeaderClick != null) {
                    Icon(
                        Icons.AutoMirrored.Filled.KeyboardArrowRight,
                        contentDescription = "Open $title",
                        tint = Multiplex.palette.textSecondary,
                        modifier = Modifier.size(spacing.gutter),
                    )
                }
            }
            subtitle?.let {
                Text(
                    it,
                    style = MaterialTheme.typography.labelMedium,
                    color = Multiplex.palette.textSecondary,
                )
            }
        }
        LazyRow(
            contentPadding = PaddingValues(horizontal = spacing.gutter, vertical = spacing.quarter),
            horizontalArrangement = Arrangement.spacedBy(spacing.half),
        ) {
            items(items, key = key) { tile(it) }
        }
    }
}
