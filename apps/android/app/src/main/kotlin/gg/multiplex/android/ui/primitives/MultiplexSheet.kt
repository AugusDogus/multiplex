package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.SheetValue
import androidx.compose.material3.rememberBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.tokens.MultiplexTokens

/**
 * Native Material bottom sheet (predictive back aware) with Multiplex shape, scrim and max height.
 * It is its own window above the app, so it shows the current [LocalNotice] itself.
 */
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
        scrimColor = Multiplex.darkPalette.canvas.copy(alpha = MultiplexTokens.Primitive.SheetScrimOpacity),
    ) {
        // Capping the sheet itself would also cap the space it is anchored in, and float it above the bottom edge.
        Box {
            Column(Modifier.heightIn(max = maxHeight), content = content)
            LocalNotice.current?.let { MultiplexNotice(it, Modifier.align(Alignment.BottomCenter).padding(Multiplex.spacing.half)) }
        }
    }
}

/** Options for one thing: a sheet at the bottom of a phone, and a card in the middle of a screen that is wide or a tablet's. */
@Composable
fun MultiplexOptions(onDismiss: () -> Unit, content: @Composable ColumnScope.() -> Unit) {
    val viewport = Multiplex.viewport
    if (minOf(viewport.width, viewport.height) < TABLET_WIDTH) return MultiplexSheet(onDismiss, content)
    Dialog(onDismiss) {
        Column(
            Modifier.widthIn(max = CARD_WIDTH).heightIn(max = viewport.height * (MultiplexTokens.Primitive.SheetMaxHeightPct / 100f))
                .clip(Multiplex.sheetShape).background(Multiplex.palette.surface2).padding(top = Multiplex.spacing.gutter),
            content = content,
        )
    }
}

/** Android's own line between phones and tablets, for the shorter side. */
internal val TABLET_WIDTH = 600.dp
private val CARD_WIDTH = 520.dp
