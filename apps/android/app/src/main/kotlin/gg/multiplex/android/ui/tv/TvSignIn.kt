package gg.multiplex.android.ui.tv

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.em
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.LocalNetwork
import gg.multiplex.android.SignInStep
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.DETAILS
import gg.multiplex.android.ui.primitives.DetailsText
import gg.multiplex.android.ui.primitives.MultiplexLogo
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.screens.Avatar
import gg.multiplex.android.ui.screens.NO_SERVER_LIST
import gg.multiplex.android.ui.screens.OPEN_DOWNLOADS
import gg.multiplex.android.ui.screens.linkPrompt
import gg.multiplex.android.ui.screens.profileLabel
import gg.multiplex.android.ui.screens.rememberClock
import gg.multiplex.android.ui.screens.serverLine
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.account.HomeUser
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.reach.NextTry
import gg.multiplex.core.reach.Reaching

@Composable
private fun Centered(content: @Composable () -> Unit) {
    Column(Modifier.fillMaxSize().padding(horizontal = Tv.safeX, vertical = Tv.safeY), Arrangement.spacedBy(Tv.gap, Alignment.CenterVertically), Alignment.CenterHorizontally) { content() }
}

private const val CODE_LENGTH = 4

/** The code is spaced so each character can be read, and typed, on its own. */
private val CodeSpacing = 0.3.em

/** How much larger than the largest text the code is: it is read from a couch onto a phone. */
private const val CODE_SCALE = 2.6f

/**
 * Sign-in is the code itself: it is asked for before anyone presses anything, and shown as large
 * as the screen allows. The button gets a fresh one.
 */
@Composable
internal fun TvSignIn(step: SignInStep, onStart: () -> Unit) {
    LaunchedEffect(step == SignInStep.Idle) { if (step == SignInStep.Idle) onStart() }
    val focus = remember { TvFocus() }
    val palette = Multiplex.palette
    val type = MaterialTheme.typography
    TvFocusScope(focus, listOf(FocusRow("code", listOf("new"))), active = true, Modifier.fillMaxSize()) {
        Centered {
            MultiplexLogo(size = Tv.action + Tv.gap, tint = palette.textPrimary, contentDescription = null)
            Text("Welcome to Multiplex", Modifier.semantics { heading() }, style = type.displaySmall, color = palette.textPrimary)
            val code = step as? SignInStep.Code
            val style = type.displayLarge.let { it.copy(fontSize = it.fontSize * CODE_SCALE, lineHeight = it.lineHeight * CODE_SCALE, letterSpacing = CodeSpacing) }
            Text(if (code == null) "Sign in with your Plex account" else linkPrompt(code.linkUrl), style = type.headlineMedium, color = palette.textSecondary, textAlign = TextAlign.Center)
            Box(Modifier.height(Tv.avatar - Tv.gap), contentAlignment = Alignment.Center) {
                if (code == null) {
                    Row(Modifier.semantics { contentDescription = "Requesting a code from Plex" }, horizontalArrangement = Arrangement.spacedBy(Tv.gap)) {
                        repeat(CODE_LENGTH) { Skeleton(Modifier.size(Tv.action + Tv.gap, Tv.avatar - Tv.gap * 2)) }
                    }
                } else {
                    Text(code.code, Modifier.semantics { contentDescription = code.code.toList().joinToString(" ") }, style = style, color = palette.accent, maxLines = 1)
                }
            }
            TvButton(FocusSpot("code", "new"), "Get a New Code", onStart, busy = code == null)
        }
    }
}

/** Connecting: the mark, a spinner and what is happening. */
@Composable
internal fun TvConnecting(message: String, detail: String? = null) {
    val focus = remember { TvFocus() }
    TvFocusScope(focus, listOf(FocusRow("wait", listOf("wait"))), active = true, Modifier.fillMaxSize()) {
        Centered {
            MultiplexLogo(size = Tv.action + Tv.gap, tint = Multiplex.palette.textPrimary, contentDescription = null)
            TvPressable(FocusSpot("wait", "wait"), {}, Modifier.semantics { contentDescription = message }, container = Multiplex.palette.surface2, enabled = true) {
                Row(Modifier.height(Tv.action).padding(horizontal = Tv.gap), Arrangement.spacedBy(Tv.half), Alignment.CenterVertically) {
                    BusySpinner(Modifier.size(Tv.gap))
                    Text(message, style = MaterialTheme.typography.titleSmall)
                }
            }
            if (detail != null) Text(detail, style = MaterialTheme.typography.titleSmall, color = Multiplex.palette.textSecondary)
        }
    }
}

/** Signing in went wrong. */
@Composable
internal fun TvFailed(error: PlexError, onRetry: () -> Unit) {
    val focus = remember { TvFocus() }
    var open by remember(error) { mutableStateOf(false) }
    TvFocusScope(focus, listOf(FocusRow("choices", listOfNotNull("again", "details".takeIf { error.details != null }))), active = true, Modifier.fillMaxSize()) {
        Centered {
            Text(error.message, Modifier.widthIn(max = Tv.copyWidth), style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textPrimary, textAlign = TextAlign.Center)
            Row(horizontalArrangement = Arrangement.spacedBy(Tv.half)) {
                TvButton(FocusSpot("choices", "again"), "Try Again", onRetry)
                if (error.details != null) TvButton(FocusSpot("choices", "details"), DETAILS, { open = !open })
            }
            error.details?.takeIf { open }?.let { DetailsText(it, Modifier.widthIn(max = Tv.copyWidth)) }
        }
    }
}

/** What the buttons under a server that does not answer are, in order. */
internal fun reachWays(state: Reaching, hasDownloads: Boolean, homeBlocked: Boolean): List<String> =
    listOfNotNull("again", "allow".takeIf { homeBlocked && state.mayBeAtHome }, "other".takeIf { state.failure?.other != null }, "servers", "offline".takeIf { hasDownloads }, "sign-out")

/** Signed in, but the server has not answered: what it waits for, then why and what can be done. */
@Composable
internal fun TvReach(viewModel: AppViewModel, state: Reaching, choosing: Boolean, onChoosing: (Boolean) -> Unit, onOffline: (() -> Unit)?) {
    if (!state.hasCard) return TvConnecting(state.connecting, state.signedIn)
    if (choosing) return TvServerChoices(viewModel, state) { onChoosing(false) }
    val focus = remember { TvFocus() }
    val type = MaterialTheme.typography
    val palette = Multiplex.palette
    val now by rememberClock()
    val other = state.failure?.other
    val homeBlocked by viewModel.homeBlocked.collectAsStateWithLifecycle()
    val ways = reachWays(state, onOffline != null, homeBlocked)
    TvFocusScope(focus, listOf(FocusRow("choices", ways)), active = true, Modifier.fillMaxSize()) {
        Centered {
            Text(state.title, Modifier.semantics { heading() }, style = type.headlineMedium, color = palette.textPrimary, textAlign = TextAlign.Center)
            Text(
                listOfNotNull(state.reason(homeBlocked), other?.let { "${it.name} answers." }).joinToString(" "),
                Modifier.widthIn(max = Tv.copyWidth),
                style = type.bodyLarge,
                color = palette.textPrimary,
                textAlign = TextAlign.Center,
            )
            Row(Modifier.height(Tv.gap), Arrangement.spacedBy(Tv.half), Alignment.CenterVertically) {
                if (state.next is NextTry.Trying) BusySpinner(Modifier.size(Tv.gap))
                Text(state.status(now), style = type.titleSmall, color = palette.textSecondary)
            }
            Row(horizontalArrangement = Arrangement.spacedBy(Tv.half)) {
                // It keeps its focus while a try is under way, and does nothing then.
                TvButton(FocusSpot("choices", "again"), "Try Again", viewModel::tryAgain)
                if ("allow" in ways) TvButton(FocusSpot("choices", "allow"), LocalNetwork.ALLOW, viewModel::allowHome)
                if (other != null) TvButton(FocusSpot("choices", "other"), "Open ${other.name}", { onChoosing(true); viewModel.pickServer(other) })
                TvButton(FocusSpot("choices", "servers"), "Choose Server", { onChoosing(true) })
                if (onOffline != null) TvButton(FocusSpot("choices", "offline"), OPEN_DOWNLOADS, onOffline)
                TvButton(FocusSpot("choices", "sign-out"), "Sign Out", viewModel::signOut)
            }
        }
    }
}

@Composable
internal fun TvServerChoices(viewModel: AppViewModel, state: Reaching, onBack: () -> Unit) {
    val focus = remember { TvFocus() }
    val pick by viewModel.serverPick.collectAsStateWithLifecycle()
    val servers = state.failure?.servers.orEmpty()
    val type = MaterialTheme.typography
    val palette = Multiplex.palette
    BackHandler(onBack = onBack)
    TvFocusScope(focus, servers.map { FocusRow(it.machineIdentifier, listOf("server")) } + FocusRow("back", listOf("back")), active = true, Modifier.fillMaxSize()) {
        Centered {
            Text("Choose Server", Modifier.semantics { heading() }, style = type.headlineMedium, color = palette.textPrimary)
            if (servers.isEmpty()) Text(NO_SERVER_LIST, style = type.bodyLarge, color = palette.textSecondary)
            servers.forEach { server ->
                TvRowItem(FocusSpot(server.machineIdentifier, "server"), server.name, { viewModel.pickServer(server) }, Modifier.width(Tv.panel).height(Tv.menuItem + Tv.half), detail = serverLine(server, pick))
            }
            TvButton(FocusSpot("back", "back"), "Back", onBack)
        }
    }
}

/** Who is watching: shown once after signing in, when the account's home has more than one person in it. */
@Composable
internal fun TvProfilePicker(profiles: List<HomeUser>, current: String, focus: TvFocus, active: Boolean, onPick: (HomeUser) -> Unit) {
    val palette = Multiplex.palette
    LaunchedEffect(Unit) { focus.remember(FocusSpot("profiles", current)) }
    TvFocusScope(focus, listOf(FocusRow("profiles", profiles.map { it.uuid })), active, Modifier.fillMaxSize()) {
        Centered {
            Text("Who's watching?", Modifier.padding(bottom = Tv.gap).semantics { heading() }, style = MaterialTheme.typography.displaySmall, color = palette.textPrimary)
            Row(horizontalArrangement = Arrangement.spacedBy(Tv.gap * 2)) {
                profiles.forEach { user ->
                    Column(Modifier.width(Tv.avatar), Arrangement.spacedBy(Tv.half), Alignment.CenterHorizontally) {
                        TvPressable(FocusSpot("profiles", user.uuid), { onPick(user) }, Modifier.semantics { contentDescription = "${user.title}, ${profileLabel(user)}" }, shape = CircleShape) {
                            Box(Modifier.padding(Tv.quarter)) { Avatar(user.title, user.thumb, Tv.avatar - Tv.gap) }
                        }
                        Text(user.title, style = MaterialTheme.typography.titleSmall, color = palette.textPrimary, maxLines = 1)
                        Text(profileLabel(user), style = MaterialTheme.typography.labelMedium, color = palette.textSecondary, maxLines = 1)
                    }
                }
            }
        }
    }
}
