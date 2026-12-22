package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.SheetValue
import androidx.compose.material3.rememberBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.tokens.MultiplexTokens

/** Native Material bottom sheet (predictive back aware) with Multiplex shape, scrim and max height. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun MultiplexSheet(onDismiss: () -> Unit, content: @Composable ColumnScope.() -> Unit) {
    val radius = MultiplexTokens.Primitive.SheetRadiusPx.dp
    val maxHeight = Multiplex.viewport.height * (MultiplexTokens.Primitive.SheetMaxHeightPct / 100f)
    ModalBottomSheet(
        onDismissRequest = onDismiss,
        sheetState = rememberBottomSheetState(SheetValue.Hidden, enabledValues = setOf(SheetValue.Hidden, SheetValue.Expanded)),
        // The sheet meets the bottom edge of the screen, so only its top is rounded.
        shape = RoundedCornerShape(topStart = radius, topEnd = radius),
        containerColor = Multiplex.palette.surface2,
        contentColor = Multiplex.palette.textPrimary,
        scrimColor = Multiplex.palette.canvas.copy(alpha = MultiplexTokens.Primitive.SheetScrimOpacity),
    ) {
        // Capping the sheet itself would also cap the space it is anchored in, and float it above the bottom edge.
        Column(Modifier.heightIn(max = maxHeight), content = content)
    }
}
