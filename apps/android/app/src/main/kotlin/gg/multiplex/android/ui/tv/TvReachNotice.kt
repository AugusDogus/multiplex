package gg.multiplex.android.ui.tv

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.CloudOff
import androidx.compose.material.icons.filled.KeyboardArrowUp
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.LocalNetwork
import gg.multiplex.android.ui.LacksAll
import gg.multiplex.android.ui.LocalPageReach
import gg.multiplex.android.ui.PageReach
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.screens.OPEN_DOWNLOADS
import gg.multiplex.android.ui.screens.rememberClock
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.reach.NextTry
import gg.multiplex.core.reach.Reaching

private const val NOTICE = "notice"

/** What the notice offers, in rows that fit it. Another server can only stand in for Home's. */
internal fun noticeWays(state: Reaching, isHome: Boolean, hasDownloads: Boolean, homeBlocked: Boolean): List<FocusRow> = listOf(
    listOfNotNull("again", "servers".takeIf { isHome && state.hasServers }),
    listOfNotNull("offline".takeIf { hasDownloads }),
    listOfNotNull("allow".takeIf { homeBlocked && state.mayBeAtHome }),
).filter { it.isNotEmpty() }.mapIndexed { index, ways -> FocusRow("$NOTICE:$index", ways) }

/**
 * In the corner of whatever page is open while its server is gone. It never takes focus: pressing up
 * from the top of the page leads here, and down or Back leads back.
 */
@Composable
internal fun TvReachNotice(viewModel: AppViewModel, active: Boolean, hasDownloads: Boolean, onChoose: () -> Unit, onDownloads: () -> Unit, onLeave: () -> Unit, modifier: Modifier = Modifier) {
    val reach = LocalPageReach.current
    val state = reach.reaching ?: return
    if (reach.lacks.whole > 0) return
    val focus = remember { TvFocus() }
    val now by rememberClock()
    val homeBlocked by viewModel.homeBlocked.collectAsStateWithLifecycle()
    val ways = noticeWays(state, reach.isHome, hasDownloads, homeBlocked)
    val palette = Multiplex.palette
    val type = MaterialTheme.typography
    BackHandler(enabled = active, onBack = onLeave)
    TvFocusScope(focus, ways, active, modifier.padding(top = Tv.safeY, end = Tv.safeX), onEdge = { if (it == Direction.Down) onLeave() }) {
        Column(Modifier.widthIn(max = Tv.copyWidth).background(palette.surface2, Tv.panelShape).padding(Tv.half + Tv.quarter), Arrangement.spacedBy(Tv.half)) {
            Row(Modifier.semantics(mergeDescendants = true) { liveRegion = LiveRegionMode.Polite }, Arrangement.spacedBy(Tv.half), Alignment.CenterVertically) {
                Icon(Icons.Default.CloudOff, null, Modifier.size(Tv.gap), tint = palette.warning)
                Text(state.title, style = type.titleSmall, color = palette.textPrimary)
            }
            Text(state.notice(homeBlocked, reach.lacks.count > 0), style = type.bodySmall, color = palette.textSecondary)
            Row(horizontalArrangement = Arrangement.spacedBy(Tv.half), verticalAlignment = Alignment.CenterVertically) {
                if (state.next is NextTry.Trying) BusySpinner(Modifier.size(Tv.gap - Tv.quarter)) else if (!active) Icon(Icons.Default.KeyboardArrowUp, null, Modifier.size(Tv.gap - Tv.quarter), tint = palette.textSecondary)
                Text(state.status(now), style = type.labelMedium, color = palette.textSecondary)
            }
            Ways(viewModel, ways, Alignment.Start, onChoose, onDownloads)
        }
    }
}

@Composable
private fun Ways(viewModel: AppViewModel, ways: List<FocusRow>, side: Alignment.Horizontal, onChoose: () -> Unit, onDownloads: () -> Unit) {
    Column(verticalArrangement = Arrangement.spacedBy(Tv.half), horizontalAlignment = side) {
        ways.forEach { row ->
            Row(horizontalArrangement = Arrangement.spacedBy(Tv.half)) {
                for (way in row.items) {
                    val spot = FocusSpot(row.key, way)
                    when (way) {
                        "again" -> TvButton(spot, "Try Again", viewModel::tryAgain)
                        "servers" -> TvButton(spot, "Choose Server", onChoose)
                        "offline" -> TvButton(spot, OPEN_DOWNLOADS, onDownloads)
                        else -> TvButton(spot, LocalNetwork.ALLOW, viewModel::allowHome)
                    }
                }
            }
        }
    }
}

/** What a page without anything to show has in its middle while its server is gone, in place of the notice, and the [rows] focus has there. */
internal class TvAway(val rows: List<FocusRow>, val message: @Composable () -> Unit)

internal val LocalTvAway = compositionLocalOf<TvAway?> { null }

@Composable
internal fun rememberTvAway(viewModel: AppViewModel, reach: PageReach, hasDownloads: Boolean, onChoose: () -> Unit, onDownloads: () -> Unit): TvAway? {
    val state = reach.reaching ?: return null
    val homeBlocked by viewModel.homeBlocked.collectAsStateWithLifecycle()
    val ways = noticeWays(state, reach.isHome, hasDownloads, homeBlocked).mapIndexed { index, row -> row.copy(start = index == 0) }
    return TvAway(ways) {
        val now by rememberClock()
        val type = MaterialTheme.typography
        Column(Modifier.fillMaxSize().padding(start = Tv.inset, end = Tv.safeX, bottom = Tv.safeY), Arrangement.spacedBy(Tv.gap, Alignment.CenterVertically), Alignment.CenterHorizontally) {
            Text(state.title, Modifier.semantics { heading(); liveRegion = LiveRegionMode.Polite }, style = type.headlineMedium, color = Multiplex.palette.textPrimary, textAlign = TextAlign.Center)
            Text(state.notice(homeBlocked, reach.lacks.count > 0), Modifier.widthIn(max = Tv.copyWidth), style = type.bodyLarge, color = Multiplex.palette.textPrimary, textAlign = TextAlign.Center)
            Row(Modifier.height(Tv.gap), Arrangement.spacedBy(Tv.half), Alignment.CenterVertically) {
                if (state.next is NextTry.Trying) BusySpinner(Modifier.size(Tv.gap))
                Text(state.status(now), style = type.titleSmall, color = Multiplex.palette.textSecondary)
            }
            Ways(viewModel, ways, Alignment.CenterHorizontally, onChoose, onDownloads)
        }
    }
}

/** Where focus is on a page that has nothing yet: on its skeleton, or with [isAway] on what can be done about it. */
@Composable
internal fun waitingRows(isAway: Boolean): List<FocusRow> = LocalTvAway.current?.rows?.takeIf { isAway } ?: SkeletonRows

/** What such a page shows. */
@Composable
internal fun TvWaiting(isAway: Boolean, skeleton: @Composable () -> Unit) {
    val away = LocalTvAway.current
    if (!isAway || away == null) return skeleton()
    LacksAll(LocalPageReach.current.lacks)
    away.message()
}
