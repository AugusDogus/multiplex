package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.tokens.MultiplexTokens

/** A small fact in a box: a type, a library, a genre, a year. [filled] is the first of its row. */
@Composable
fun MultiplexBadge(text: String, modifier: Modifier = Modifier, filled: Boolean = true) {
    val palette = Multiplex.palette
    val shape = RoundedCornerShape((MultiplexTokens.Primitive.TileRadiusPx / 2).dp)
    Text(
        text,
        style = MaterialTheme.typography.bodySmall,
        color = palette.textPrimary,
        maxLines = 1,
        modifier = modifier
            .then(if (filled) Modifier.background(palette.surface3, shape) else Modifier.border(1.dp, palette.surface4, shape))
            .padding(horizontal = Multiplex.spacing.quarter, vertical = 2.dp),
    )
}
