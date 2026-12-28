package gg.multiplex.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import coil3.compose.AsyncImage
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.LiveTv
import gg.multiplex.android.Opening
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.LocalServer
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.android.ui.tv.serverImage
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Channel
import gg.multiplex.core.media.EpgCell
import gg.multiplex.core.media.EpgGrid
import gg.multiplex.tokens.MultiplexTokens
import java.text.DateFormat
import java.util.Date
import kotlinx.coroutines.delay

private const val NOW_LINE_REFRESH_MS = 60_000L
private const val HOUR_MINUTES = 60

/** Slots of [MultiplexTokens.Primitive.EpgSlotMinutes] in the hour each column of the guide stands for. */
private const val SLOTS_PER_HOUR = HOUR_MINUTES / MultiplexTokens.Primitive.EpgSlotMinutes

/** What the guide has loaded for the server on screen. */
internal sealed interface Guide {
    data object Loading : Guide
    data object None : Guide
    data class Ready(val tv: LiveTv) : Guide
}

/** The guide of [server], loaded with [load], and again once it no longer starts at the present. */
@Composable
internal fun rememberGuide(server: VerifiedServer, now: Long, load: suspend () -> LiveTv?): Guide {
    var guide by remember(server) { mutableStateOf<Guide>(Guide.Loading) }
    val stale = (guide as? Guide.Ready)?.tv?.isCurrent(now) == false
    // One that could not be read again is asked for again a little later.
    LaunchedEffect(server, stale, if (stale) now / LiveTv.MAX_AGE_MS else 0) {
        // A guide just reloaded is no longer stale, which is no reason to load it once more.
        if (stale || guide == Guide.Loading) guide = load()?.let(Guide::Ready) ?: Guide.None
    }
    return guide
}

/** Live TV as a time grid: channels down the side, hours across the top, and a line at the present. */
@Composable
internal fun LiveTvScreen(viewModel: AppViewModel) {
    val server = LocalServer.current
    var now by remember { mutableLongStateOf(System.currentTimeMillis()) }
    LaunchedEffect(Unit) {
        while (true) {
            delay(NOW_LINE_REFRESH_MS)
            now = System.currentTimeMillis()
        }
    }
    when (val g = rememberGuide(server, now) { viewModel.liveTv(server) }) {
        Guide.Loading -> Box(Modifier.fillMaxSize().padding(screenPadding())) { Skeleton(Modifier.fillMaxWidth().height(Multiplex.viewport.height / 3)) }
        Guide.None -> Message("${server.name} has no Live TV tuner or DVR set up.")
        is Guide.Ready -> GuideGrid(g.tv, now, viewModel)
    }
}

@Composable
private fun GuideGrid(tv: LiveTv, now: Long, viewModel: AppViewModel) {
    val nav = LocalNavigator.current
    val server = LocalServer.current
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val viewport = Multiplex.viewport
    val slotMinutes = MultiplexTokens.Primitive.EpgSlotMinutes
    val channelColumn = viewport.width * (MultiplexTokens.Primitive.EpgChannelColumnPct / 100f)
    val hourWidth = channelColumn * if (viewport.isExpanded) 1f else 1.5f
    val slotWidth = hourWidth / SLOTS_PER_HOUR
    val rowHeight = viewport.vh(MultiplexTokens.Primitive.EpgRowHeightVh)
    val headerHeight = spacing.gutter * 2
    val slots = ((tv.windowEndMs - tv.windowStartMs) / (slotMinutes * 60_000L)).toInt()
    val cells = remember(tv) { EpgGrid.layout(tv.guide, tv.windowStartMs, tv.windowEndMs, slotMinutes) }
    val opening by viewModel.opening.collectAsStateWithLifecycle()
    val tuning = (opening as? Opening.Channel)?.airing
    val channels = tv.channels.ifEmpty { cells.keys.map { Channel(it, it) } }
    val clock = remember { DateFormat.getTimeInstance(DateFormat.SHORT) }
    val nowOffset: Dp = slotWidth * ((now - tv.windowStartMs).toFloat() / (slotMinutes * 60_000f))
    val edge = palette.surface4

    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(screenPadding())) {
        Row(Modifier.fillMaxWidth().clip(Multiplex.sheetShape).background(palette.surface1).border(1.dp, edge, Multiplex.sheetShape)) {
            Column(Modifier.width(channelColumn)) {
                Box(Modifier.fillMaxWidth().height(headerHeight), contentAlignment = Alignment.Center) { NowPill(clock.format(Date(now))) }
                channels.forEach { ChannelCell(it, rowHeight) }
            }
            Box(Modifier.width(1.dp).height(headerHeight + rowHeight * channels.size).background(edge))
            // One scroller for the hours, the programs and the line, so they can never drift apart.
            Box(Modifier.weight(1f).horizontalScroll(rememberScrollState())) {
                // Behind the programs: each draws its own piece under its title, which the line would strike through.
                if (now in tv.windowStartMs until tv.windowEndMs) NowLine(Modifier.offset(x = nowOffset, y = headerHeight).height(rowHeight * channels.size))
                Column(Modifier.width(slotWidth * slots)) {
                    Row(Modifier.height(headerHeight), verticalAlignment = Alignment.CenterVertically) {
                        repeat(slots) { slot ->
                            val time = tv.windowStartMs + slot * slotMinutes * 60_000L
                            Box(Modifier.width(slotWidth)) {
                                // Half hours keep their place; only the hours are named, at the time they mark.
                                if (time % (HOUR_MINUTES * 60_000L) == 0L) {
                                    Text(clock.format(Date(time)), style = MaterialTheme.typography.labelLarge, color = palette.textPrimary, maxLines = 1, softWrap = false, overflow = TextOverflow.Visible, modifier = Modifier.padding(start = spacing.quarter))
                                }
                            }
                        }
                    }
                    channels.forEach { channel ->
                        Box(Modifier.fillMaxWidth().height(rowHeight)) {
                            val airing = cells[channel.id].orEmpty()
                            if (airing.isEmpty()) {
                                Text("No programming scheduled", style = MaterialTheme.typography.bodySmall, color = palette.textSecondary, modifier = Modifier.align(Alignment.CenterStart).padding(start = spacing.half))
                            }
                            airing.forEach { cell ->
                                ProgramCell(cell, slotWidth, nowOffset, live = cell.airing.startsAtMs <= now && now < cell.airing.endsAtMs, tuning = cell.airing == tuning) {
                                    viewModel.tune(server, tv.dvr(channel), cell.airing, channel)
                                    nav.playerOpen = true
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun ChannelCell(channel: Channel, height: Dp) {
    val palette = Multiplex.palette
    val server = LocalServer.current
    Column(Modifier.fillMaxWidth().height(height).padding(horizontal = Multiplex.spacing.half), verticalArrangement = Arrangement.Center) {
        val size = Multiplex.spacing.gutter
        channel.thumb?.let { serverImage(server, it, size, size) }?.let { AsyncImage(it, null, Modifier.size(size), contentScale = ContentScale.Fit) }
        Text(channel.title, style = MaterialTheme.typography.labelLarge, color = palette.textPrimary, maxLines = if (channel.thumb == null) 2 else 1, overflow = TextOverflow.Ellipsis)
        channel.vcn?.let { Text("Channel $it", style = MaterialTheme.typography.bodySmall, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis) }
    }
}

@Composable
private fun ProgramCell(cell: EpgCell, slotWidth: Dp, nowOffset: Dp, live: Boolean, tuning: Boolean, onTune: () -> Unit) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val gap = 2.dp
    val start = slotWidth * cell.startSlot
    val fill = if (live) palette.surface4 else palette.surface2
    Box(
        Modifier
            .offset(x = start)
            .width(slotWidth * cell.spanSlots)
            .fillMaxHeight()
            .padding(gap)
            .clip(Multiplex.tileShape)
            .background(fill)
            .clickable(enabled = live, role = Role.Button, onClickLabel = "Watch", onClick = onTune),
    ) {
        if (live) NowLine(Modifier.offset(x = nowOffset - start - gap).fillMaxHeight())
        Text(cell.airing.title, modifier = Modifier.padding(spacing.half).background(fill), style = MaterialTheme.typography.titleSmall, color = if (live) palette.textPrimary else palette.textSecondary, maxLines = 2, overflow = TextOverflow.Ellipsis)
        if (tuning) BusySpinner(Modifier.align(Alignment.BottomEnd).padding(spacing.half).size(spacing.gutter).semantics { contentDescription = "Tuning ${cell.airing.title}" })
    }
}

/** The present, as a line down the guide. */
@Composable
private fun NowLine(modifier: Modifier) = Box(modifier.width(MultiplexTokens.Primitive.EpgNowLineWidthPx.dp).background(Multiplex.palette.accent))

/** The time, over the channels, where it cannot cover the hours. */
@Composable
private fun NowPill(label: String) {
    Text(
        label,
        style = MaterialTheme.typography.labelMedium,
        color = Multiplex.palette.onAccent,
        maxLines = 1,
        modifier = Modifier
            .clip(Multiplex.tileShape)
            .background(Multiplex.palette.accent)
            .padding(horizontal = Multiplex.spacing.quarter, vertical = 2.dp)
            .semantics { contentDescription = "Now $label" },
    )
}
