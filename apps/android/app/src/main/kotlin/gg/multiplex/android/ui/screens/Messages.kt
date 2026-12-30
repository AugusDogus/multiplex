package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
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
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import gg.multiplex.android.ui.LocalPageReach
import gg.multiplex.android.ui.isSaid
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.DETAILS
import gg.multiplex.android.ui.primitives.DetailsText
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.net.PlexError

/** A whole screen with nothing to list, and why. */
@Composable
internal fun Message(message: String, onRetry: (() -> Unit)? = null) {
    Column(Modifier.fillMaxSize().padding(LocalChromePadding.current).padding(horizontal = Multiplex.spacing.gutter)) { InlineMessage(message, onRetry) }
}

/** A whole screen that could not load. */
@Composable
internal fun Message(error: PlexError, onRetry: () -> Unit) {
    if (LocalPageReach.current.isDoubted) {
        Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) { BusySpinner(Modifier.size(Multiplex.spacing.gutter * 2).semantics { contentDescription = "Trying again" }) }
    }
    Column(Modifier.fillMaxSize().padding(LocalChromePadding.current).padding(horizontal = Multiplex.spacing.gutter)) { InlineMessage(error, onRetry) }
}

/** The same inside a screen that has other things on it. */
@Composable
internal fun InlineMessage(message: String, onRetry: (() -> Unit)? = null, details: String? = null) {
    Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.half)) {
        Text(message, style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary)
        ErrorActions(details) { if (onRetry != null) OutlinedButton(onClick = onRetry) { Text("Try Again") } }
    }
}

/** Says nothing that the notice over the page says already; [lacks] is whether the page misses something for [error]. */
@Composable
internal fun InlineMessage(error: PlexError, onRetry: () -> Unit, lacks: Boolean = true) {
    if (!isSaid(error, lacks)) InlineMessage(error.message, onRetry, error.details)
}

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
