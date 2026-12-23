package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.ContainedLoadingIndicator
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import android.content.ClipData
import android.content.ClipboardManager
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalUriHandler
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import gg.multiplex.android.SignInStep
import gg.multiplex.android.ui.primitives.BusySpinner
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

/** Share of the screen above the logo on every sign-in step, so the brand never moves between them. */
private const val BRAND_TOP_FRACTION = 0.24f

/** Client-direct PIN sign-in: the user types the short code at plex.tv/link on any device. */
@Composable
fun SignInScreen(step: SignInStep, onStart: () -> Unit, onCancel: () -> Unit) = Column(
    Modifier
        .fillMaxSize()
        .safeDrawingPadding()
        // Short landscape screens scroll to the end of the code step.
        .verticalScroll(rememberScrollState())
        .padding(start = Multiplex.spacing.gutter, end = Multiplex.spacing.gutter, bottom = Multiplex.spacing.gutter)
        .padding(top = Multiplex.viewport.height * BRAND_TOP_FRACTION),
    verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.half),
    horizontalAlignment = Alignment.CenterHorizontally,
) {
    val palette = Multiplex.palette
    MultiplexLogo(size = Multiplex.spacing.gutter * 3, tint = palette.textPrimary, contentDescription = null)
    Text("Welcome to Multiplex", style = MaterialTheme.typography.displaySmall, color = palette.textPrimary)
    when (step) {
        SignInStep.Idle, SignInStep.Requesting -> {
            val requesting = step == SignInStep.Requesting
            Text("Sign in with your Plex account to continue", style = MaterialTheme.typography.bodyLarge, color = palette.textSecondary, textAlign = TextAlign.Center)
            Button(onClick = onStart, enabled = !requesting) {
                Box(contentAlignment = Alignment.Center) {
                    // The hidden label keeps the button's size while the spinner stands in for it.
                    Text("Sign in with Plex", Modifier.alpha(if (requesting) 0f else 1f))
                    if (requesting) BusySpinner(Modifier.size(ButtonDefaults.IconSize).semantics { contentDescription = "Requesting a code from Plex" })
                }
            }
        }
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
                Text(openLinkLabel(step.linkUrl))
            }
            TextButton(onClick = onCancel, colors = ButtonDefaults.textButtonColors(contentColor = palette.textSecondary)) { Text("Cancel") }
            CompositionLocalProvider(LocalContentColor provides palette.textSecondary) {
                BusySpinner(Modifier.size(ButtonDefaults.IconSize).semantics { contentDescription = "Waiting for the code to be linked" })
            }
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
fun linkPrompt(linkUrl: String): String = "Go to ${linkAddress(linkUrl)} and enter"

/** `Copy code & open plex.tv/link`, for the same endpoint. */
fun openLinkLabel(linkUrl: String): String = "Copy code & open ${linkAddress(linkUrl)}"

private fun linkAddress(linkUrl: String): String = linkUrl.removePrefix("https://")
