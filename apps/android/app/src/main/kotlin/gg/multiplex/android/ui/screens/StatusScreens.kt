package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.material3.Button
import androidx.compose.material3.ContainedLoadingIndicator
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import android.content.ClipData
import android.content.ClipboardManager
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalUriHandler
import androidx.compose.ui.text.style.TextAlign
import gg.multiplex.android.SignInStep
import gg.multiplex.android.ui.primitives.MultiplexLogo
import gg.multiplex.android.ui.theme.Multiplex

@Composable
private fun Centered(content: @Composable () -> Unit) {
    Column(
        Modifier.fillMaxSize().safeDrawingPadding().padding(Multiplex.spacing.gutter),
        verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.half, Alignment.CenterVertically),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) { content() }
}

@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
fun LoadingScreen(message: String) = Centered {
    ContainedLoadingIndicator()
    Text(message, style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textSecondary)
}

/** Client-direct PIN sign-in: the user types the short code at plex.tv/link on any device. */
@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
fun SignInScreen(step: SignInStep, onStart: () -> Unit) = Centered {
    val palette = Multiplex.palette
    MultiplexLogo(size = Multiplex.spacing.gutter * 3, tint = palette.textPrimary, contentDescription = null)
    Text("Multiplex", style = MaterialTheme.typography.displaySmall, color = palette.textPrimary)
    when (step) {
        SignInStep.Idle -> {
            Button(onClick = onStart) { Text("Sign in with Plex") }
        }
        SignInStep.Requesting -> ContainedLoadingIndicator()
        is SignInStep.Code -> {
            val context = LocalContext.current
            val uriHandler = LocalUriHandler.current
            Text(linkPrompt(step.linkUrl), style = MaterialTheme.typography.bodyLarge, color = palette.textSecondary, textAlign = TextAlign.Center)
            Text(step.code, style = MaterialTheme.typography.displayLarge, color = palette.accent)
            Button(onClick = {
                context.getSystemService(ClipboardManager::class.java)
                    ?.setPrimaryClip(ClipData.newPlainText("Plex link code", step.code))
                uriHandler.openUri(step.linkUrl)
            }) {
                Text("Copy code & open plex.tv/link")
            }
            ContainedLoadingIndicator()
        }
    }
}

@Composable
fun ErrorScreen(message: String, onRetry: () -> Unit, onSignOut: () -> Unit, onOffline: (() -> Unit)?) = Centered {
    Text(message, style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textPrimary, textAlign = TextAlign.Center)
    if (onOffline != null) Button(onClick = onOffline) { Text("Open Offline Downloads") }
    Row(horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.half)) {
        Button(onClick = onRetry) { Text("Retry") }
        OutlinedButton(onClick = onSignOut) { Text("Sign out") }
    }
}

/** `Go to plex.tv/link and enter`, for the endpoint the app signs in against. */
fun linkPrompt(linkUrl: String): String = "Go to ${linkUrl.removePrefix("https://")} and enter"
