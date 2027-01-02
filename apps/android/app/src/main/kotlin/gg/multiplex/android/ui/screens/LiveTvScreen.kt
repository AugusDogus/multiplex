package gg.multiplex.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.wrapContentWidth
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.LibrarySource
import gg.multiplex.android.LiveTv
import gg.multiplex.android.Opening
import gg.multiplex.android.ui.AwayPage
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.LocalServer
import gg.multiplex.android.ui.ServerScope
import gg.multiplex.android.ui.TitleFollows
import gg.multiplex.android.ui.isServerAway
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.ChannelLogo
import gg.multiplex.android.ui.primitives.FastScroll
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.LocalReturns
import gg.multiplex.android.ui.primitives.LongPage
import gg.multiplex.android.ui.primitives.PullToRefresh
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.primitives.SkeletonStack
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Channel
import gg.multiplex.core.media.EpgCell
import gg.multiplex.core.media.EpgGrid
import gg.multiplex.tokens.MultiplexTokens
import java.text.DateFormat
import java.util.Date
import kotlin.math.roundToInt
import kotlinx.coroutines.delay

private const val NOW_LINE_REFRESH_MS = 60_000L
private const val HOUR_MINUTES = 60

/** Slots of [MultiplexTokens.Primitive.EpgSlotMinutes] in the hour each column of the guide stands for. */
private const val SLOTS_PER_HOUR = HOUR_MINUTES / MultiplexTokens.Primitive.EpgSlotMinutes

/** An hour on a phone, in channel columns: half an hour has room for a word or two. */
private const val PHONE_HOUR = 2.4f

/** What the guide has loaded for the server on screen. */
internal sealed interface Guide {
    data object Loading : Guide
    data object None : Guide
    data class Ready(val tv: LiveTv) : Guide
}

/** The guide of [server], loaded with [load], and again once it no longer starts at the present or somebody [asked] for it. */
@Composable
internal fun rememberGuide(server: VerifiedServer, now: Long, asked: Int = 0, load: suspend () -> LiveTv?): Guide {
    var guide by remember(server) { mutableStateOf<Guide>(Guide.Loading) }
    val stale = (guide as? Guide.Ready)?.tv?.isCurrent(now) == false
    // One that could not be read again is asked for again a little later.
    LaunchedEffect(server, stale, if (stale) now / LiveTv.MAX_AGE_MS else 0, LocalReturns.current, asked) {
        // A guide just reloaded is no longer stale, which is no reason to load it once more. None may only mean that the server was gone.
        if (stale || asked > 0 || guide !is Guide.Ready) guide = load()?.let(Guide::Ready) ?: Guide.None
    }
    return guide
}

/** The Live TV of [source]'s server. Without one it is still being found out who has it, or nobody does. */
@Composable
internal fun LiveTvPlace(source: LibrarySource.OnServer?, isLooking: Boolean, viewModel: AppViewModel) {
    when {
        source != null -> ServerScope(viewModel, source.server) { LiveTvScreen(viewModel) }
        isLooking -> GuideSkeleton("Loading the guide")
        else -> Message("None of your servers has a Live TV tuner or DVR set up.")
    }
}

/** Live TV as a time grid: channels down the side, hours across the top, and a line at the present. */
@Composable
private fun LiveTvScreen(viewModel: AppViewModel) {
    val server = LocalServer.current
    var now by remember { mutableLongStateOf(System.currentTimeMillis()) }
    LaunchedEffect(Unit) {
        while (true) {
            delay(NOW_LINE_REFRESH_MS)
            now = System.currentTimeMillis()
        }
    }
    var asked by remember(server) { mutableIntStateOf(0) }
    val loaded = rememberGuide(server, now, asked) { viewModel.liveTv(server) }
    val skeleton = @Composable { GuideSkeleton("Loading the guide") }
    when (val g = loaded) {
        Guide.Loading -> skeleton()
        Guide.None -> if (isServerAway()) AwayPage(skeleton) else Message("${server.name} has no Live TV tuner or DVR set up.")
        is Guide.Ready -> PullToRefresh(
            LocalChromePadding.current.calculateTopPadding(),
            onRefresh = {
                if (viewModel.liveTv(server, again = true) != null) {
                    now = System.currentTimeMillis()
                    asked++
                }
            },
        ) { GuideGrid(g.tv, now, viewModel) }
    }
}

/** How large the parts of the guide are. */
private class GuideSize(val channelWidth: Dp, val slotWidth: Dp, val logoHeight: Dp, val rowHeight: Dp, val headerHeight: Dp)

@Composable
private fun guideSize(): GuideSize {
    val spacing = Multiplex.spacing
    val viewport = Multiplex.viewport
    val channelColumn = viewport.width * (MultiplexTokens.Primitive.EpgChannelColumnPct / 100f)
    val names = with(LocalDensity.current) { MaterialTheme.typography.labelMedium.lineHeight.toDp() } * PHONE_NAME_LINES
    val row = viewport.vh(MultiplexTokens.Primitive.EpgRowHeightVh)
    val logoHeight = if (viewport.isExpanded) row - spacing.half else spacing.gutter * 2
    return GuideSize(
        channelWidth = channelColumn * if (viewport.isExpanded) 1f else PHONE_CHANNELS,
        slotWidth = channelColumn * (if (viewport.isExpanded) 1f else PHONE_HOUR) / SLOTS_PER_HOUR,
        logoHeight = logoHeight,
        rowHeight = maxOf(row, if (viewport.isExpanded) names else logoHeight + names),
        headerHeight = spacing.gutter * 2,
    )
}

/** How many half hours the programs of the skeleton last, over and over. */
private val SKELETON_SLOTS = listOf(2, 1, 3, 2)

/** Channels and programs in the places they will have, down past the bottom of the window. */
@Composable
internal fun GuideSkeleton(label: String) {
    val spacing = Multiplex.spacing
    val size = guideSize()
    Box(Modifier.fillMaxSize().padding(start = spacing.gutter, end = spacing.gutter, top = LocalChromePadding.current.calculateTopPadding() + size.headerHeight)) {
        SkeletonStack(label, size.rowHeight) { first ->
            Row(Modifier.height(size.rowHeight).clipToBounds()) {
                Skeleton(Modifier.width(size.channelWidth).fillMaxHeight().padding(spacing.quarter))
                Row(Modifier.weight(1f).wrapContentWidth(Alignment.Start, unbounded = true)) {
                    repeat(SKELETON_SLOTS.size * 2) { Skeleton(Modifier.width(size.slotWidth * SKELETON_SLOTS[(first + it) % SKELETON_SLOTS.size]).fillMaxHeight().padding(spacing.quarter / 2)) }
                }
            }
        }
    }
}

@Composable
private fun GuideGrid(tv: LiveTv, now: Long, viewModel: AppViewModel) {
    val nav = LocalNavigator.current
    val server = LocalServer.current
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val slotMinutes = MultiplexTokens.Primitive.EpgSlotMinutes
    val size = guideSize()
    val (channelWidth, slotWidth) = size.channelWidth to size.slotWidth
    val (rowHeight, headerHeight) = size.rowHeight to size.headerHeight
    val slots = ((tv.windowEndMs - tv.windowStartMs) / (slotMinutes * 60_000L)).toInt()
    val cells = remember(tv) { EpgGrid.layout(tv.guide, tv.windowStartMs, tv.windowEndMs, slotMinutes) }
    val opening by viewModel.opening.collectAsStateWithLifecycle()
    val tuning = (opening as? Opening.Channel)?.airing
    val channels = tv.channels.ifEmpty { cells.keys.map { Channel(it, it) } }
    val clock = remember { DateFormat.getTimeInstance(DateFormat.SHORT) }
    val nowOffset: Dp = slotWidth * ((now - tv.windowStartMs).toFloat() / (slotMinutes * 60_000f))
    val edge = palette.surface4

    val scroll = rememberScrollState()
    TitleFollows(scroll) { scroll.value }
    val list = remember(scroll) { LongPage(scroll) }
    FastScroll(list, screenPadding(), bubble = { channels.getOrNull((list.position * channels.lastIndex).roundToInt())?.let { it.vcn ?: it.title } }) {
        Column(Modifier.fillMaxSize().verticalScroll(scroll).padding(screenPadding())) {
            Row(Modifier.fillMaxWidth().clip(Multiplex.sheetShape).background(palette.surface1).border(1.dp, edge, Multiplex.sheetShape)) {
                Column(Modifier.width(channelWidth)) {
                    Box(Modifier.fillMaxWidth().height(headerHeight), contentAlignment = Alignment.Center) { NowPill(clock.format(Date(now))) }
                    channels.forEach { ChannelCell(it, channelWidth, size.logoHeight, rowHeight) }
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
}

/** A channel's logo with its name and number: beside it where the column is wide, under it on a phone. */
@Composable
private fun ChannelCell(channel: Channel, width: Dp, logoHeight: Dp, height: Dp) {
    val palette = Multiplex.palette
    val type = MaterialTheme.typography
    val spacing = Multiplex.spacing
    val server = LocalServer.current
    val names = @Composable {
        Text(channel.title, style = type.labelMedium, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
        channel.vcn?.let { Text(it, style = type.bodySmall, color = palette.textSecondary, maxLines = 1) }
    }
    if (Multiplex.viewport.isExpanded) {
        Row(Modifier.fillMaxWidth().height(height).padding(horizontal = spacing.half), Arrangement.spacedBy(spacing.half), Alignment.CenterVertically) {
            ChannelLogo(server, channel.thumb, logoHeight * LOGO_RATIO, logoHeight)
            Column(Modifier.weight(1f)) { names() }
        }
    } else {
        Column(Modifier.fillMaxWidth().height(height).padding(horizontal = spacing.half), Arrangement.Center) {
            ChannelLogo(server, channel.thumb, width - spacing.half * 2, logoHeight)
            Spacer(Modifier.height(spacing.quarter / 2))
            names()
        }
    }
}

/** Most channels have a wide logo, and a square one still fills this box from top to bottom. */
internal const val LOGO_RATIO = 1.75f

/** A phone's channel column in shares of the token's, so the names have room under the logos. */
private const val PHONE_CHANNELS = 1.3f

/** Lines of the smallest text a channel has under its logo on a phone, with the gaps around them. */
private const val PHONE_NAME_LINES = 2.6f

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
        val style = MaterialTheme.typography.titleSmall
        val lines = titleLines(cell.airing.title, style, slotWidth * cell.spanSlots - gap * 2 - spacing.half * 2)
        // Its own background, a little larger than the words, so that the line for now stops short of them.
        Text(cell.airing.title, Modifier.padding(spacing.quarter).background(fill).padding(spacing.quarter), style = style, color = if (live) palette.textPrimary else palette.textSecondary, maxLines = lines, overflow = TextOverflow.Ellipsis)
        if (tuning) BusySpinner(Modifier.align(Alignment.BottomEnd).padding(spacing.half).size(spacing.gutter).semantics { contentDescription = "Tuning ${cell.airing.title}" })
    }
}

/** Two lines for a [title] whose every word fits in [width], else one: a word is cut at its end, never broken in the middle. */
@Composable
private fun titleLines(title: String, style: TextStyle, width: Dp): Int {
    val measurer = rememberTextMeasurer()
    val room = with(LocalDensity.current) { width.toPx() }
    return remember(title, style, room) { if (title.split(' ').all { measurer.measure(it, style, softWrap = false).size.width <= room }) 2 else 1 }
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
