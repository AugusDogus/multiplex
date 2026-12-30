package gg.multiplex.android.ui

import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.reach.Reaching
import gg.multiplex.core.reach.ServerLoss

/** Counts what is missing from the page on screen until its server answers. */
@Stable
internal class PageLacks {
    var count by mutableIntStateOf(0)
}

/** How the server of the page on screen stands. One notice says so, and nothing on the page repeats it. */
internal data class PageReach(
    /** Set while the server is gone. */
    val reaching: Reaching? = null,
    /** Whether something just failed, and it is being found out whether the server is there. */
    val isDoubted: Boolean = false,
    /** Whether the page is of the server Home shows, for which another could stand in. */
    val isHome: Boolean = true,
    val lacks: PageLacks = PageLacks(),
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
    val lacks = remember(page) { PageLacks() }
    return PageReach(gone[id], id in doubted, isHome = id == home, lacks)
}

/**
 * Whether [error] needs no words where it happened, because the notice over the page has them. With
 * [lacks] the page misses something for it, rather than showing it as it was last time.
 */
@Composable
internal fun isSaid(error: PlexError, lacks: Boolean = true): Boolean {
    val reach = LocalPageReach.current
    if (ServerLoss.of(error) == null || !reach.isQuiet) return false
    if (lacks) {
        DisposableEffect(reach.lacks) {
            reach.lacks.count++
            onDispose { reach.lacks.count-- }
        }
    }
    return true
}
