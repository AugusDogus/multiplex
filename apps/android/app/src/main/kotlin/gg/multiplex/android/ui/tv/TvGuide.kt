package gg.multiplex.android.ui.tv

import androidx.compose.foundation.ScrollState
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.BringIntoViewSpec
import androidx.compose.foundation.gestures.LocalBringIntoViewSpec
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.type
import androidx.compose.ui.layout.boundsInParent
import androidx.compose.ui.layout.onPlaced
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.IntOffset
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.LiveTv
import gg.multiplex.android.ui.isServerAway
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.ChannelLogo
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.screens.Guide
import gg.multiplex.android.ui.screens.LOGO_RATIO
import gg.multiplex.android.ui.screens.rememberGuide
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Channel
import gg.multiplex.core.media.EpgAiring
import gg.multiplex.core.media.EpgCell
import gg.multiplex.core.media.EpgGrid
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.tokens.MultiplexTokens
import java.text.DateFormat
import java.util.Date
import kotlin.math.abs
import kotlin.math.roundToInt

/** One channel's line of the guide. */
internal data class GuideLine(val channel: Channel, val cells: List<EpgCell>) {
    val key: String get() = "channel:${channel.id}"
    val row: FocusRow get() = FocusRow(key, cells.map(::cellKey))

    /** The program that is on at [atMs], else the nearest one. */
    fun at(atMs: Long): EpgCell = cells.firstOrNull { atMs in it.airing.startsAtMs until it.airing.endsAtMs }
        ?: cells.minBy { minOf(abs(it.airing.startsAtMs - atMs), abs(it.airing.endsAtMs - atMs)) }

    companion object {
        fun cellKey(cell: EpgCell): String = "${cell.airing.startsAtMs}:${cell.airing.ratingKey}"

        /** Every channel, with one block standing for its whole evening when nothing is listed, so it can still be watched. */
        fun of(tv: LiveTv): List<GuideLine> {
            val slots = (tv.windowEndMs - tv.windowStartMs) / SLOT_MS.toFloat()
            val cells = EpgGrid.layout(tv.guide, tv.windowStartMs, tv.windowEndMs, MultiplexTokens.Primitive.EpgSlotMinutes)
            return tv.channels.ifEmpty { cells.keys.map { Channel(it, it) } }.distinctBy { it.id }.map { channel ->
                val listed = cells[channel.id].orEmpty().distinctBy(::cellKey)
                GuideLine(channel, listed.ifEmpty { listOf(EpgCell(EpgAiring(channel.id, channel.id, channel.title, tv.windowStartMs, tv.windowEndMs, onAir = true, partKey = null), 0f, slots)) })
            }
        }
    }
}

private const val SLOT_MS = MultiplexTokens.Primitive.EpgSlotMinutes * 60_000L

/** The channel a press of up or down leads to from [from], on what it shows at [atMs]; null past either end. */
internal fun guideStep(lines: List<GuideLine>, from: FocusSpot?, down: Boolean, atMs: Long): FocusSpot? {
    val index = lines.indexOfFirst { it.key == from?.row }
    val line = lines.getOrNull(index + if (down) 1 else -1) ?: return null
    return FocusSpot(line.key, GuideLine.cellKey(line.at(atMs)))
}

/** Scrolls only as far as it takes to show the focused program, and shows the start of one too wide to fit. */
private class ShowWhole(private val margin: Float) : BringIntoViewSpec {
    override fun calculateScrollDistance(offset: Float, size: Float, containerSize: Float): Float = when {
        offset < 0 -> offset
        offset + size <= containerSize -> 0f
        size + margin >= containerSize -> offset
        else -> minOf(offset, offset + size - containerSize + margin)
    }
}

@Composable
internal fun TvLiveTvPage(page: TvPage.LiveTv, viewModel: AppViewModel, nav: TvNavigator, active: Boolean) {
    val server = page.server
    val now = rememberNow()
    val loaded = rememberGuide(server, now) { viewModel.liveTv(server)?.takeIf { it.channels.isNotEmpty() || it.guide.isNotEmpty() } }
    val isAway = loaded == Guide.None && isServerAway()
    val guide = if (isAway) Guide.Loading else loaded
    val focus = nav.focus(page)
    when (val g = guide) {
        is Guide.Ready -> GuideGrid(g.tv, server, now, viewModel, nav, focus, active)
        else -> {
            OnStage(null)
            TvFocusScope(focus, if (g == Guide.Loading) waitingRows(isAway) else MessageRows, active, Modifier.fillMaxSize(), onEdge = menuEdge(nav)) {
                Box(Modifier.fillMaxSize()) {
                    if (g == Guide.Loading) TvWaiting(isAway) { Box(Modifier.padding(top = Tv.shelfTop)) { GuideSkeleton() } } else TvMessage("${server.name} has no Live TV tuner or DVR set up.", null)
                }
            }
        }
    }
}

@Composable
private fun GuideSkeleton() {
    val row = Multiplex.viewport.vh(MultiplexTokens.Primitive.EpgRowHeightVh)
    Column(Modifier.padding(start = Tv.inset, top = Tv.tab), Arrangement.spacedBy(Tv.quarter)) {
        TvPlaceholder(FocusSpot(SKELETON, "0"), "Loading the guide", Modifier.fillMaxWidth().height(row))
        repeat(5) { Skeleton(Modifier.fillMaxWidth().height(row)) }
    }
}

@Composable
private fun GuideGrid(tv: LiveTv, server: VerifiedServer, now: Long, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val lines = remember(tv) { GuideLine.of(tv) }
    val clock = remember { DateFormat.getTimeInstance(DateFormat.SHORT) }
    // Where in time the viewer is looking. Up and down keep it, so walking the channels stays on tonight at nine.
    var lookingAt by remember(tv.windowStartMs) { mutableLongStateOf(now) }
    LaunchedEffect(tv.windowStartMs) { lines.forEach { focus.remember(FocusSpot(it.key, GuideLine.cellKey(it.at(now)))) } }
    val line = lines.firstOrNull { it.key == focus.current?.row } ?: lines.first()
    val cell = line.cells.firstOrNull { GuideLine.cellKey(it) == focus.current?.item } ?: line.at(now)
    val airing = cell.airing
    val live = now in airing.startsAtMs until airing.endsAtMs
    val span = "${clock.format(Date(airing.startsAtMs))} to ${clock.format(Date(airing.endsAtMs))}"
    val stage = airingStage(server, line.channel, airing, if (live) timeLeftOn(airing, now) else span)
    OnStage(stage)

    val channelWidth = Multiplex.viewport.width * (MultiplexTokens.Primitive.EpgChannelColumnPct / 100f) * CHANNEL_SHARE
    val programs = Multiplex.viewport.width - Tv.inset - channelWidth
    val slot = programs / (SLOTS_ACROSS + MultiplexTokens.Primitive.ShelfPeekFraction)
    val rowHeight = Multiplex.viewport.vh(MultiplexTokens.Primitive.EpgRowHeightVh)
    val scroll = rememberScrollState()

    TvFocusScope(
        focus,
        lines.map { it.row },
        active,
        Modifier.fillMaxSize(),
        onEdge = menuEdge(nav),
        onKey = { event ->
            val down = event.type == KeyEventType.KeyDown
            when (event.key) {
                Key.DirectionUp, Key.DirectionDown, Key.ChannelUp, Key.ChannelDown -> {
                    val toNext = event.key == Key.DirectionDown || event.key == Key.ChannelDown
                    if (down) guideStep(lines, focus.current, toNext, lookingAt)?.let(focus::go)
                    true
                }
                Key.DirectionLeft, Key.DirectionRight -> {
                    if (down) {
                        val index = line.cells.indexOf(cell) + if (event.key == Key.DirectionRight) 1 else -1
                        line.cells.getOrNull(index)?.let { lookingAt = maxOf(it.airing.startsAtMs, tv.windowStartMs) }
                    }
                    false
                }
                else -> false
            }
        },
    ) {
        TvTitleBlock(stage, Modifier.padding(start = Tv.inset, top = titleTop(tabbed = false)))
        Column(Modifier.fillMaxSize().padding(top = Tv.shelfTop)) {
            Row(Modifier.padding(start = Tv.inset).height(Tv.tab), verticalAlignment = Alignment.CenterVertically) {
                Text("Today", Modifier.width(channelWidth).padding(start = Tv.half), style = MaterialTheme.typography.labelLarge, color = Multiplex.palette.textSecondary)
                Row(Modifier.horizontalScroll(scroll, enabled = false)) {
                    repeat(((tv.windowEndMs - tv.windowStartMs) / SLOT_MS).toInt()) { index ->
                        Text(clock.format(Date(tv.windowStartMs + index * SLOT_MS)), Modifier.width(slot).padding(start = Tv.half), style = MaterialTheme.typography.labelLarge, color = Multiplex.palette.textSecondary, maxLines = 1)
                    }
                }
            }
            Box(Modifier.fillMaxSize()) {
                // Behind the programs: each draws its own piece around its title, which the line would strike through.
                NowLine(slot * ((now - tv.windowStartMs).toFloat() / SLOT_MS), scroll, Modifier.padding(start = Tv.inset + channelWidth).heightIn(max = (rowHeight + Tv.quarter) * lines.size))
                TvColumn(lines.map { it.key }, rest = rowHeight + Tv.quarter, gap = Tv.quarter) {
                    items(lines, key = { it.key }) { entry ->
                        Row(Modifier.padding(start = Tv.inset).height(rowHeight)) {
                            ChannelCell(entry.channel, server, Modifier.width(channelWidth).fillMaxHeight())
                            Programs(entry, tv, now, slot, scroll, awaiting = nav.awaiting) { picked ->
                                val onNow = entry.at(now).airing.takeIf { now in it.startsAtMs until it.endsAtMs }
                                when {
                                    nav.awaiting != null -> Unit
                                    picked == onNow -> nav.tune(server, tv.dvr(entry.channel), picked, entry.channel)
                                    else -> nav.openPanel(TvPanel.Program(server, tv.dvr(entry.channel), entry.channel, picked, onNow))
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

/** Half hours across the guide before the next one peeks in. */
private const val SLOTS_ACROSS = 3

/** The token's channel column is a share of a page without a rail; this one starts right of it. */
private const val CHANNEL_SHARE = 0.85f

@Composable
private fun ChannelCell(channel: Channel, server: VerifiedServer, modifier: Modifier) {
    val palette = Multiplex.palette
    Row(modifier.padding(end = Tv.half), Arrangement.spacedBy(Tv.half), Alignment.CenterVertically) {
        ChannelLogo(server, channel.thumb, Tv.action * LOGO_RATIO, Tv.action)
        Column(Modifier.weight(1f)) {
            Text(channel.title, style = MaterialTheme.typography.labelLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            channel.vcn?.let { Text(it, style = MaterialTheme.typography.labelMedium, color = palette.textSecondary, maxLines = 1) }
        }
    }
}

@Composable
private fun Programs(line: GuideLine, tv: LiveTv, now: Long, slot: Dp, scroll: ScrollState, awaiting: String?, onPick: (EpgAiring) -> Unit) {
    val palette = Multiplex.palette
    val density = LocalDensity.current
    val margin = with(density) { Tv.gap.toPx() }
    val pad = Tv.half
    val lineWidth = Tv.px(MultiplexTokens.Primitive.EpgNowLineWidthPx)
    val nowAt = slot * ((now - tv.windowStartMs).toFloat() / SLOT_MS)
    val total = slot * ((tv.windowEndMs - tv.windowStartMs) / SLOT_MS.toFloat())
    CompositionLocalProvider(LocalBringIntoViewSpec provides remember(margin) { ShowWhole(margin) }) {
        Box(Modifier.fillMaxSize().horizontalScroll(scroll)) {
            Box(Modifier.width(total).fillMaxHeight()) {
                line.cells.forEach { cell ->
                    val airing = cell.airing
                    val live = now in airing.startsAtMs until airing.endsAtMs
                    val left = slot * cell.startSlot
                    TvPressable(
                        FocusSpot(line.key, GuideLine.cellKey(cell)),
                        onClick = { onPick(airing) },
                        modifier = Modifier.offset(x = left).width(slot * cell.spanSlots).fillMaxHeight().padding(end = Tv.quarter / 2)
                            .semantics { contentDescription = listOfNotNull(airing.program?.let(MediaFacts::title) ?: airing.title, line.channel.title, "on now".takeIf { live }).joinToString() },
                        shape = Tv.tileShape,
                        container = if (live) palette.surface4 else palette.surface2,
                        content = if (live) palette.textPrimary else palette.textSecondary,
                    ) {
                        var words by remember { mutableStateOf(Rect.Zero) }
                        // A program that began off screen keeps its name in view.
                        fun Density.shift() = (scroll.value - left.roundToPx()).coerceAtLeast(0)
                        Row(
                            Modifier.fillMaxSize().clipToBounds()
                                .drawBehind {
                                    if (!live) return@drawBehind
                                    val x = (nowAt - left).toPx()
                                    val width = lineWidth.toPx()
                                    val start = words.left + shift() + pad.toPx()
                                    val gap = if (x + width >= start && x <= start + words.width) words.top..words.bottom else size.height..size.height
                                    drawRect(palette.live, Offset(x, 0f), Size(width, gap.start))
                                    drawRect(palette.live, Offset(x, gap.endInclusive), Size(width, size.height - gap.endInclusive))
                                }
                                .offset { IntOffset(shift(), 0) }
                                .padding(horizontal = pad),
                            Arrangement.spacedBy(Tv.half),
                            Alignment.CenterVertically,
                        ) {
                            if (awaiting == airing.ratingKey && live) BusySpinner(Modifier.size(Tv.gap).semantics { contentDescription = "Tuning ${line.channel.title}" })
                            Column(Modifier.onPlaced { words = it.boundsInParent() }) {
                                Text(airing.program?.let(MediaFacts::title) ?: airing.title, style = MaterialTheme.typography.labelLarge, maxLines = 1, overflow = TextOverflow.Ellipsis)
                                val second = if (airing.program == null) null else airing.program?.let(MediaFacts::secondaryTitle) ?: timeLeftOn(airing, now).takeIf { live }
                                second?.let { Text(it, style = MaterialTheme.typography.labelMedium, maxLines = 1, overflow = TextOverflow.Ellipsis) }
                            }
                        }
                    }
                }
            }
        }
    }
}

/** The present, as a line down every channel. */
@Composable
private fun NowLine(at: Dp, scroll: ScrollState, modifier: Modifier) {
    Box(modifier.fillMaxSize().clipToBounds()) {
        Box(
            Modifier.offset { IntOffset(at.toPx().roundToInt() - scroll.value, 0) }
                .width(Tv.px(MultiplexTokens.Primitive.EpgNowLineWidthPx)).fillMaxHeight().background(Multiplex.palette.live),
        )
    }
}

/** A program that is not on yet: when it is, what it is, and the way to its channel. */
@Composable
internal fun ProgramPanel(panel: TvPanel.Program, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val airing = panel.airing
    val clock = remember { DateFormat.getTimeInstance(DateFormat.SHORT) }
    val onNow = panel.onNow
    TvPanelList(
        focus,
        active,
        airing.program?.let(MediaFacts::title) ?: airing.title,
        listOfNotNull(
            onNow?.let { now ->
                PanelEntry("watch", "Watch ${panel.channel.title} Now", detail = now.program?.let(MediaFacts::title) ?: now.title, icon = Icons.Default.PlayArrow) { nav.tune(panel.server, panel.dvr, now, panel.channel) }
            },
            PanelEntry("close", "Close", onClick = nav::popPanel),
        ),
        subtitle = listOfNotNull(airing.program?.let(MediaFacts::secondaryTitle), "${panel.channel.title}, ${clock.format(Date(airing.startsAtMs))} to ${clock.format(Date(airing.endsAtMs))}").joinToString("\n"),
        note = airing.program?.summary,
    )
}
