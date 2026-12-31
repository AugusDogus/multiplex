package gg.multiplex.android.ui.screens

import android.content.ClipData
import android.content.ClipboardManager
import android.os.SystemClock
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Dns
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.ContainedLoadingIndicator
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.State
import androidx.compose.runtime.getValue
import androidx.compose.runtime.produceState
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalUriHandler
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.LinkAnnotation
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.TextLinkStyles
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.style.LineBreak
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextDecoration
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.withLink
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LifecycleEventEffect
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.LocalNetwork
import gg.multiplex.android.ServerPick
import gg.multiplex.android.SignInStep
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.MultiplexLogo
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.reach.NextTry
import gg.multiplex.core.reach.Reaching
import gg.multiplex.core.reach.ServerChoice
import kotlinx.coroutines.delay

@Composable
private fun Centered(content: @Composable () -> Unit) {
    Column(
        Modifier.fillMaxSize().safeDrawingPadding().padding(Multiplex.spacing.gutter),
        verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.half, Alignment.CenterVertically),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) { content() }
}

/** A page with nothing else on it: a card with the logo, as signing in has it. */
@Composable
private fun LogoCard(content: @Composable ColumnScope.() -> Unit) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Box(Modifier.fillMaxSize().safeDrawingPadding().padding(spacing.gutter), Alignment.Center) {
        Column(
            // Large text on a small phone scrolls inside the card.
            Modifier.widthIn(max = CardWidth).fillMaxWidth().clip(Multiplex.sheetShape).background(palette.surface1).border(1.dp, palette.surface3, Multiplex.sheetShape)
                .verticalScroll(rememberScrollState()).padding(spacing.gutter + spacing.half),
            Arrangement.spacedBy(spacing.half),
            Alignment.CenterHorizontally,
        ) {
            Box(Modifier.size(spacing.gutter * 3).clip(Multiplex.tileShape).background(palette.surface3), Alignment.Center) {
                MultiplexLogo(size = spacing.gutter * 1.5f, tint = palette.textPrimary, contentDescription = null)
            }
            content()
        }
    }
}

private val CardWidth = 420.dp

@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
fun LoadingScreen(message: String, detail: String? = null) = Centered {
    ContainedLoadingIndicator()
    Text(message, style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textSecondary, textAlign = TextAlign.Center)
    if (detail != null) Text(detail, style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary, textAlign = TextAlign.Center)
}

/** Share of the screen above the logo on every sign-in step, so the brand never moves between them. */
private const val BRAND_TOP_FRACTION = 0.24f

internal const val FINISH_SIGN_IN = "Finish signing in on Plex"
internal const val OPEN_SIGN_IN = "Open Plex sign-in"
internal const val WAITING_FOR_SIGN_IN = "Waiting for Plex sign-in"

/** Client-direct sign-in on Plex's own page. Against the emulator the user types the short code instead. */
@Composable
fun SignInScreen(step: SignInStep, onStart: () -> Unit, onOpenPage: (String) -> Unit, onReturn: () -> Unit, onCancel: () -> Unit) = Column(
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
                    if (requesting) BusySpinner(Modifier.size(ButtonDefaults.IconSize).semantics { contentDescription = "Connecting to Plex" })
                }
            }
            LegalLines(Modifier.padding(top = Multiplex.spacing.gutter))
        }
        is SignInStep.Browser -> {
            // Whoever closed the page, or came back from it, may be signed in already.
            LifecycleEventEffect(Lifecycle.Event.ON_RESUME) { onReturn() }
            Text(FINISH_SIGN_IN, style = MaterialTheme.typography.bodyLarge, color = palette.textSecondary, textAlign = TextAlign.Center)
            Button(onClick = { onOpenPage(step.page) }) { Text(OPEN_SIGN_IN) }
            TextButton(onClick = onCancel, colors = ButtonDefaults.textButtonColors(contentColor = palette.textSecondary)) { Text("Cancel") }
            CompositionLocalProvider(LocalContentColor provides palette.textSecondary) {
                BusySpinner(Modifier.size(ButtonDefaults.IconSize).semantics { contentDescription = WAITING_FOR_SIGN_IN })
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

/** Whose terms signing in accepts, and whose app this is not. */
@Composable
private fun LegalLines(modifier: Modifier) {
    val links = TextLinkStyles(SpanStyle(color = Multiplex.palette.textPrimary, textDecoration = TextDecoration.Underline))
    val text = buildAnnotatedString {
        append("By signing in, you agree to ")
        withLink(LinkAnnotation.Url(PLEX_TERMS_URL, links)) { append("Plex's Terms of Service") }
        append(" and ")
        withLink(LinkAnnotation.Url(PLEX_PRIVACY_URL, links)) { append("Plex's Privacy Policy") }
        append(".")
    }
    // Lines of about the same length, so no word is left alone on the last one.
    val style = MaterialTheme.typography.bodySmall.copy(color = Multiplex.palette.textSecondary, textAlign = TextAlign.Center, lineBreak = LineBreak.Heading)
    Column(modifier.widthIn(max = LegalWidth), Arrangement.spacedBy(Multiplex.spacing.quarter), Alignment.CenterHorizontally) {
        Text(text, style = style)
        Text(NOT_AFFILIATED, style = style)
    }
}

private val LegalWidth = 320.dp

@Composable
internal fun ErrorScreen(error: PlexError, onRetry: () -> Unit) = LogoCard {
    Text(error.message, style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textPrimary, textAlign = TextAlign.Center)
    ErrorActions(error.details) { Button(onClick = onRetry) { Text("Try Again") } }
}

/**
 * Signed in, but the server has not answered: what it waits for, then why and what can be done.
 * Downloads need no server, so [onOffline] opens them when there are any.
 */
@Composable
internal fun ReachScreen(viewModel: AppViewModel, state: Reaching, choosing: Boolean, onChoosing: (Boolean) -> Unit, onOffline: (() -> Unit)?) {
    if (!state.hasCard) {
        LoadingScreen(state.connecting, state.signedIn)
        return
    }
    if (choosing) {
        ServerChoices(viewModel, state) { onChoosing(false) }
        return
    }
    val type = MaterialTheme.typography
    val palette = Multiplex.palette
    val now by rememberClock()
    val homeBlocked by viewModel.homeBlocked.collectAsStateWithLifecycle()
    val wide = Modifier.fillMaxWidth()
    LogoCard {
        Text(state.title, Modifier.semantics { heading() }, style = type.headlineSmall, color = palette.textPrimary, textAlign = TextAlign.Center)
        Text(state.reason(homeBlocked), style = type.bodyLarge, color = palette.textPrimary, textAlign = TextAlign.Center)
        val other = state.failure?.other
        if (other != null) Text("${other.name} answers.", style = type.bodyLarge, color = palette.textPrimary, textAlign = TextAlign.Center)
        TryStatus(state, now)
        Button(onClick = viewModel::tryAgain, wide, enabled = state.next !is NextTry.Trying) { Text("Try Again") }
        if (homeBlocked && state.mayBeAtHome) FilledTonalButton(onClick = viewModel::allowHome, wide) { Text(LocalNetwork.ALLOW) }
        if (other != null) {
            FilledTonalButton(onClick = { onChoosing(true); viewModel.pickServer(other) }, wide) { Text("Open ${other.name}", maxLines = 1, overflow = TextOverflow.Ellipsis) }
        }
        if (onOffline != null) FilledTonalButton(onClick = onOffline, wide) { Text(OPEN_DOWNLOADS) }
        OutlinedButton(onClick = { onChoosing(true) }, wide) { Text("Choose Server") }
        TextButton(onClick = viewModel::signOut, wide) { Text("Sign Out") }
    }
}

@Composable
internal fun TryStatus(state: Reaching, nowMs: Long) = Row(
    horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.half),
    verticalAlignment = Alignment.CenterVertically,
) {
    if (state.next is NextTry.Trying) BusySpinner(Modifier.size(Multiplex.spacing.gutter))
    Text(state.status(nowMs), style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary)
}

/** The clock the tries run by, for the seconds left. */
@Composable
internal fun rememberClock(): State<Long> = produceState(SystemClock.elapsedRealtime()) {
    while (true) {
        value = SystemClock.elapsedRealtime()
        delay(CLOCK_MS)
    }
}

private const val CLOCK_MS = 250L

/** What the list says about [server]. */
internal fun serverLine(server: ServerChoice, pick: ServerPick?): String = when {
    pick?.machineIdentifier == server.machineIdentifier -> if (pick.failed) "That server is not reachable from here either." else "Connecting to ${server.name}"
    server.reachable -> "Reachable"
    else -> "Not reachable"
}

/** Between the edge of an icon button and its glyph. */
private val ArrowMargin = 12.dp

internal const val NO_SERVER_LIST = "plex.tv lists your servers, and it has not answered yet."

@Composable
internal fun ServerChoices(viewModel: AppViewModel, state: Reaching, onBack: () -> Unit) {
    val pick by viewModel.serverPick.collectAsStateWithLifecycle()
    val servers = state.failure?.servers.orEmpty()
    val spacing = Multiplex.spacing
    BackHandler(onBack = onBack)
    Column(Modifier.fillMaxSize().safeDrawingPadding(), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
        // The arrow, the title and the servers' icons start on one line down the page.
        IconButton(onClick = onBack, Modifier.padding(start = (spacing.gutter - ArrowMargin).coerceAtLeast(0.dp))) { Icon(Icons.AutoMirrored.Filled.ArrowBack, "Back") }
        Text("Choose Server", Modifier.padding(horizontal = spacing.gutter).semantics { heading() }, style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary)
        if (servers.isEmpty()) Text(NO_SERVER_LIST, Modifier.padding(horizontal = spacing.gutter), style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textSecondary)
        LazyColumn(Modifier.weight(1f)) {
            items(servers, key = { it.machineIdentifier }) { server ->
                val opening = pick?.let { it.machineIdentifier == server.machineIdentifier && !it.failed } == true
                ListItem(
                    onClick = { viewModel.pickServer(server) },
                    leadingContent = { Icon(Icons.Default.Dns, null) },
                    trailingContent = if (opening) ({ BusySpinner(Modifier.size(spacing.gutter)) }) else null,
                    supportingContent = { Text(serverLine(server, pick)) },
                    contentPadding = PaddingValues(horizontal = spacing.gutter, vertical = spacing.half),
                ) { Text(server.name) }
            }
        }
    }
}

/** `Go to plex.tv/link and enter`, for the endpoint the app signs in against. */
fun linkPrompt(linkUrl: String): String = "Go to ${linkAddress(linkUrl)} and enter"

/** `Copy code & open plex.tv/link`, for the same endpoint. */
fun openLinkLabel(linkUrl: String): String = "Copy code & open ${linkAddress(linkUrl)}"

private fun linkAddress(linkUrl: String): String = linkUrl.removePrefix("https://")
