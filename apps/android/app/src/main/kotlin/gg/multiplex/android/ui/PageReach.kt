package gg.multiplex.android.ui

import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.ui.primitives.CountMissing
import gg.multiplex.android.ui.primitives.LocalMissing
import gg.multiplex.android.ui.primitives.Missing
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.reach.Reaching
import gg.multiplex.core.reach.ServerLoss

/** How the server of the page on screen stands. One notice says so, and nothing on the page repeats it. */
internal data class PageReach(
    /** Set while the server is gone. */
    val reaching: Reaching? = null,
    /** Whether something just failed, and it is being found out whether the server is there. */
    val isDoubted: Boolean = false,
    /** Whether the page is of the server Home shows, for which another could stand in. */
    val isHome: Boolean = true,
    val lacks: Missing = Missing(),
) {
    val isQuiet: Boolean get() = isDoubted || reaching != null
}

internal val LocalPageReach = compositionLocalOf { PageReach() }

/** Every server as it is reached now, for the addresses of pictures. */
internal val LocalKnownServers = compositionLocalOf<Map<String, VerifiedServer>> { emptyMap() }

/** Follows the server of the page on screen: [server], or Home's where a page is of no server in particular. */
@Composable
internal fun rememberPageReach(viewModel: AppViewModel, server: String?, home: String, page: String): PageReach {
    val id = server ?: home
    LaunchedEffect(id) { viewModel.lookAtServer(id) }
    val gone by viewModel.gone.collectAsStateWithLifecycle()
    val doubted by viewModel.doubted.collectAsStateWithLifecycle()
    val lacks = remember(page) { Missing() }
    return PageReach(gone[id], id in doubted, isHome = id == home, lacks)
}

/** A page on whose server [reach] tells. */
@Composable
internal fun PageReachScope(reach: PageReach, content: @Composable () -> Unit) =
    CompositionLocalProvider(LocalPageReach provides reach, LocalMissing provides reach.lacks.takeIf { reach.reaching != null }, content = content)

/** For what covers the page and its notice, such as a sheet: there an error has to be said once more. */
@Composable
internal fun OverPage(content: @Composable () -> Unit) = PageReachScope(PageReach(), content)

/**
 * Whether [error] needs no words where it happened, because the notice over the page has them. What is
 * missing then keeps its skeleton. With [lacks] the page misses something for it, rather than showing
 * it as it was last time.
 */
@Composable
internal fun isSaid(error: PlexError?, lacks: Boolean = true): Boolean = error != null && ServerLoss.of(error) != null && isServerAway(lacks)

/** Whether the server of the page is gone, or may be: what is empty says nothing then about what there is. */
@Composable
internal fun isServerAway(lacks: Boolean = true): Boolean {
    val reach = LocalPageReach.current
    if (!reach.isQuiet) return false
    if (lacks) CountMissing(reach.lacks)
    return true
}

/** What a page without anything to show has in its middle while its server is gone, in place of the notice. */
internal val LocalAwayPage = compositionLocalOf<(@Composable () -> Unit)?> { null }

/** A page that has nothing but its [skeleton] to show. Once its server is known to be gone, it says so in its middle. */
@Composable
internal fun AwayPage(skeleton: @Composable () -> Unit) {
    val away = LocalAwayPage.current
    val reach = LocalPageReach.current
    if (away == null || reach.reaching == null) return skeleton()
    LacksAll(reach.lacks)
    away()
}

@Composable
internal fun LacksAll(missing: Missing) = DisposableEffect(missing) {
    missing.whole++
    onDispose { missing.whole-- }
}
