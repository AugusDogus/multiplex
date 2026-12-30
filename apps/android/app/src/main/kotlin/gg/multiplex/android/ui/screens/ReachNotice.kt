package gg.multiplex.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.CloudOff
import androidx.compose.material.icons.filled.ExpandLess
import androidx.compose.material.icons.filled.ExpandMore
import androidx.compose.material3.Button
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.LocalNetwork
import gg.multiplex.android.ui.LocalBottomChrome
import gg.multiplex.android.ui.LocalPageReach
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.reach.NextTry

/** Wider than this, lines are hard to read. */
private val NoticeWidth = 640.dp

/** Too low for the whole notice and something of the page. */
private val LowScreen = 480.dp

internal const val OPEN_DOWNLOADS = "Open Offline Downloads"

/**
 * Over whatever page is open while its server is gone: what it waits for, why, and what can be done.
 * It goes by itself. [onChoose] picks another server, and [onDownloads] opens what needs none.
 */
@Composable
internal fun ReachNotice(viewModel: AppViewModel, onChoose: () -> Unit, onDownloads: (() -> Unit)?, modifier: Modifier = Modifier) {
    val reach = LocalPageReach.current
    val state = reach.reaching ?: return
    val chrome = LocalBottomChrome.current
    DisposableEffect(chrome) {
        chrome.saysUnreachable = true
        onDispose { chrome.saysUnreachable = false }
    }
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val type = MaterialTheme.typography
    val now by rememberClock()
    val homeBlocked by viewModel.homeBlocked.collectAsStateWithLifecycle()
    val isTight = Multiplex.largeText || Multiplex.viewport.height < LowScreen
    var isOpen by rememberSaveable { mutableStateOf(!isTight) }
    Box(modifier.fillMaxWidth().padding(horizontal = spacing.gutter, vertical = spacing.half)) {
        Column(
            Modifier.widthIn(max = NoticeWidth).fillMaxWidth().background(palette.surface3, Multiplex.tileShape).padding(start = spacing.half + spacing.quarter, bottom = spacing.half),
        ) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                Icon(Icons.Default.CloudOff, null, tint = palette.warning)
                Text(state.title, Modifier.weight(1f).semantics { heading(); liveRegion = LiveRegionMode.Polite }, style = type.titleSmall, color = palette.textPrimary, maxLines = 2, overflow = TextOverflow.Ellipsis)
                IconButton(onClick = { isOpen = !isOpen }) { Icon(if (isOpen) Icons.Default.ExpandLess else Icons.Default.ExpandMore, if (isOpen) "Show less" else "Show more", tint = palette.textSecondary) }
            }
            Column(Modifier.padding(end = spacing.half + spacing.quarter), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
                if (isOpen) {
                    val other = state.failure?.other.takeIf { reach.isHome }
                    Text(listOfNotNull(state.notice(homeBlocked, reach.lacks.count > 0), other?.let { "${it.name} answers." }).joinToString(" "), style = type.bodyMedium, color = palette.textSecondary)
                    TryStatus(state, now)
                    FlowRow(horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                        Button(onClick = viewModel::tryAgain, enabled = state.next !is NextTry.Trying) { Text("Try Again") }
                        if (homeBlocked && state.mayBeAtHome) OutlinedButton(onClick = viewModel::allowHome) { Text(LocalNetwork.ALLOW) }
                        if (onDownloads != null) OutlinedButton(onClick = onDownloads) { Text(OPEN_DOWNLOADS) }
                        if (other != null) OutlinedButton(onClick = { onChoose(); viewModel.pickServer(other) }) { Text("Open ${other.name}", maxLines = 1, overflow = TextOverflow.Ellipsis) }
                        if (reach.isHome) OutlinedButton(onClick = onChoose) { Text("Choose Server") }
                    }
                } else {
                    TryStatus(state, now)
                    // One tap away in any shape.
                    if (onDownloads != null) OutlinedButton(onClick = onDownloads) { Text(OPEN_DOWNLOADS) }
                }
            }
        }
    }
}
