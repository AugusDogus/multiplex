package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.style.TextAlign
import gg.multiplex.android.ui.AwayPage
import gg.multiplex.android.ui.isSaid
import gg.multiplex.android.ui.primitives.DETAILS
import gg.multiplex.android.ui.primitives.DetailsText
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.net.PlexError

/** A whole screen with nothing to list, and why. */
@Composable
internal fun Message(message: String, onRetry: (() -> Unit)? = null) {
    InTheMiddle { InlineMessage(message, onRetry, centered = true) }
}

/** A whole screen that could not load, or its [skeleton] while the notice over it says why. */
@Composable
internal fun Message(error: PlexError, onRetry: () -> Unit, skeleton: @Composable () -> Unit) {
    if (isSaid(error)) return AwayPage(skeleton)
    InTheMiddle { InlineMessage(error.message, onRetry, error.details, centered = true) }
}

/** What a page has of the screen, between its bar and what floats at the bottom. */
@Composable
internal fun InTheMiddle(content: @Composable () -> Unit) =
    Box(Modifier.fillMaxSize().padding(LocalChromePadding.current).padding(horizontal = Multiplex.spacing.gutter), Alignment.Center) { content() }

/** The same inside a screen that has other things on it. */
@Composable
internal fun InlineMessage(message: String, onRetry: (() -> Unit)? = null, details: String? = null, centered: Boolean = false) {
    Column(Modifier.fillMaxWidth(), Arrangement.spacedBy(Multiplex.spacing.half), if (centered) Alignment.CenterHorizontally else Alignment.Start) {
        Text(message, style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary, textAlign = if (centered) TextAlign.Center else TextAlign.Start)
        ErrorActions(details) { if (onRetry != null) OutlinedButton(onClick = onRetry) { Text("Try Again") } }
    }
}

@Composable
internal fun InlineMessage(error: PlexError, onRetry: () -> Unit) = InlineMessage(error.message, onRetry, error.details)

/** [actions], and a control beside them that shows the technical [details] below. */
@Composable
internal fun ErrorActions(details: String?, actions: @Composable () -> Unit) {
    var open by remember(details) { mutableStateOf(false) }
    Row(horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.half)) {
        actions()
        if (details != null && !open) TextButton(onClick = { open = true }) { Text(DETAILS) }
    }
    if (details != null && open) DetailsText(details)
}
