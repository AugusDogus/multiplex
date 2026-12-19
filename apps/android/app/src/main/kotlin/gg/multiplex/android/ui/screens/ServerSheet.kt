package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.Logout
import androidx.compose.material.icons.filled.Check
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import gg.multiplex.android.Home
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer

/** "Owned · Local", "Shared · Remote", "Shared · Relay". */
fun connectionLabel(server: VerifiedServer): String = listOf(
    if (server.owned) "Owned" else "Shared",
    when {
        server.relay -> "Relay"
        server.local -> "Local"
        else -> "Remote"
    },
).joinToString(" · ")

/** Settings sheet: every verified server on the account (owned first), plus the signed-in account. */
@Composable
fun ServerSheet(home: Home, onPick: (VerifiedServer) -> Unit, onSignOut: () -> Unit, onDismiss: () -> Unit) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val colors = ListItemDefaults.colors(
        containerColor = palette.surface2,
        contentColor = palette.textPrimary,
        supportingContentColor = palette.textSecondary,
        trailingContentColor = palette.textPrimary,
    )
    MultiplexSheet(onDismiss = onDismiss) {
        Text("Servers", style = MaterialTheme.typography.titleLarge, color = palette.textPrimary, modifier = Modifier.padding(horizontal = spacing.gutter))
        home.servers.forEach { server ->
            val current = server.machineIdentifier == home.server.machineIdentifier
            ListItem(
                onClick = { onPick(server) },
                supportingContent = { Text(connectionLabel(server)) },
                trailingContent = if (current) {
                    { Icon(Icons.Default.Check, "Current server") }
                } else {
                    null
                },
                colors = colors,
            ) { Text(server.name) }
        }
        HorizontalDivider(color = palette.surface4)
        ListItem(
            onClick = onSignOut,
            supportingContent = { Text("Signed in as ${home.session.user.title}") },
            leadingContent = { Icon(Icons.AutoMirrored.Filled.Logout, null) },
            colors = colors,
        ) { Text("Sign out") }
        Spacer(Modifier.height(spacing.gutter))
    }
}
