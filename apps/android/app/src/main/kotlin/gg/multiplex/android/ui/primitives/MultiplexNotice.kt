package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Snackbar
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalAccessibilityManager
import gg.multiplex.android.ui.theme.Multiplex
import kotlinx.coroutines.delay

/** One transient app message, and how to close it. */
data class Notice(val message: String, val details: String? = null, val onDismiss: () -> Unit) {
    /** Whether [details] are open. Whoever opened them is reading, so the notice then stays until it is dismissed. */
    var showsDetails by mutableStateOf(false)

    /** Past one line on a phone, the action moves under the text. */
    val isLong: Boolean get() = message.length > SINGLE_LINE_CHARS || details != null

    val durationMs: Long get() = if (isLong) LONG_MS else SHORT_MS

    private companion object {
        const val SINGLE_LINE_CHARS = 40

        /** Material's short and long snackbar durations. */
        const val SHORT_MS = 4_000L
        const val LONG_MS = 10_000L
    }
}

/** The notice on screen, for sheets: they are windows of their own, so they would cover the app's copy. */
val LocalNotice = compositionLocalOf<Notice?> { null }

/** Closes [notice] once it has been up long enough to read, or longer when accessibility settings ask for it. */
@Composable
fun NoticeTimeout(notice: Notice) {
    val accessibility = LocalAccessibilityManager.current
    LaunchedEffect(notice.message) {
        val base = notice.durationMs
        delay(accessibility?.calculateRecommendedTimeoutMillis(base, containsText = true, containsControls = true) ?: base)
        notice.onDismiss()
    }
}

@Composable
fun MultiplexNotice(notice: Notice, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    Snackbar(
        modifier = modifier,
        action = {
            val colors = ButtonDefaults.textButtonColors(contentColor = palette.textPrimary)
            Row {
                if (notice.details != null && !notice.showsDetails) TextButton(onClick = { notice.showsDetails = true }, colors = colors) { Text(DETAILS) }
                TextButton(onClick = notice.onDismiss, colors = colors) { Text("Dismiss") }
            }
        },
        actionOnNewLine = notice.isLong,
        shape = Multiplex.tileShape,
        containerColor = palette.surface3,
        contentColor = palette.textPrimary,
        actionContentColor = palette.textPrimary,
    ) {
        Column(Modifier.padding(vertical = Multiplex.spacing.quarter), verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.quarter)) {
            Text(notice.message)
            if (notice.showsDetails && notice.details != null) DetailsText(notice.details)
        }
    }
}

/** The control that shows the technical side of an error. */
const val DETAILS = "Details"

/** What a viewer can pass on when they ask for help. */
@Composable
internal fun DetailsText(details: String, modifier: Modifier = Modifier) = SelectionContainer(modifier) {
    Text(details, style = MaterialTheme.typography.bodySmall, color = Multiplex.palette.textSecondary)
}
