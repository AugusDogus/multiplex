package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.theme.Multiplex

/** A whole screen with nothing to list, and why. */
@Composable
internal fun Message(message: String, onRetry: (() -> Unit)? = null) {
    Column(Modifier.fillMaxSize().padding(LocalChromePadding.current).padding(horizontal = Multiplex.spacing.gutter)) { InlineMessage(message, onRetry) }
}

/** The same inside a screen that has other things on it. */
@Composable
internal fun InlineMessage(message: String, onRetry: (() -> Unit)? = null) {
    Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.half)) {
        Text(message, style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary)
        if (onRetry != null) OutlinedButton(onClick = onRetry) { Text("Retry") }
    }
}
