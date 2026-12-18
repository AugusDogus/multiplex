package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import gg.multiplex.android.ui.theme.Multiplex

/** Titled horizontal row of tiles; the gutter matches the tier's poster gap token. */
@Composable
fun <T> MultiplexShelf(
    title: String,
    items: List<T>,
    key: (T) -> Any,
    modifier: Modifier = Modifier,
    tile: @Composable (T) -> Unit,
) {
    if (items.isEmpty()) return
    val spacing = Multiplex.spacing
    Column(modifier, verticalArrangement = Arrangement.spacedBy(spacing.half)) {
        Text(
            title,
            style = MaterialTheme.typography.titleMedium,
            color = Multiplex.palette.textPrimary,
            modifier = Modifier.padding(horizontal = spacing.gutter),
        )
        LazyRow(
            contentPadding = PaddingValues(horizontal = spacing.gutter, vertical = spacing.quarter),
            horizontalArrangement = Arrangement.spacedBy(spacing.half),
        ) {
            items(items, key = key) { tile(it) }
        }
    }
}
