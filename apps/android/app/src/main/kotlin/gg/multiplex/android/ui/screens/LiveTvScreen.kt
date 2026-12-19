package gg.multiplex.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import gg.multiplex.android.LiveTv
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.Channel
import gg.multiplex.core.media.EpgAiring
import gg.multiplex.core.media.EpgGrid
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.delay
import java.text.DateFormat
import java.util.Date

/** EPG grid: fixed channel column, shared horizontal timeline in token-sized slots, live now line. */
@Composable
fun LiveTvScreen(liveTv: LiveTv?, onTune: (EpgAiring, Channel?) -> Unit) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val chrome = LocalChromePadding.current
    if (liveTv == null) {
        Column(Modifier.fillMaxSize().padding(chrome).padding(spacing.gutter)) {
            Text("This server has no Live TV tuner or DVR set up.", style = MaterialTheme.typography.bodyLarge, color = palette.textSecondary)
        }
        return
    }
    val viewport = Multiplex.viewport
    val slotMinutes = MultiplexTokens.Primitive.EpgSlotMinutes
    val channelColumn = viewport.width * (MultiplexTokens.Primitive.EpgChannelColumnPct / 100f)
    val slotWidth = channelColumn
    val rowHeight = viewport.vh(MultiplexTokens.Primitive.EpgRowHeightVh)
    val slots = ((liveTv.windowEndMs - liveTv.windowStartMs) / (slotMinutes * 60_000L)).toInt()
    val cells = remember(liveTv) { EpgGrid.layout(liveTv.guide, liveTv.windowStartMs, liveTv.windowEndMs, slotMinutes) }
    val channels = liveTv.channels.ifEmpty { cells.keys.map { Channel(it, it) } }
    var now by remember { mutableLongStateOf(System.currentTimeMillis()) }
    LaunchedEffect(Unit) {
        while (true) {
            delay(NOW_LINE_REFRESH_MS)
            now = System.currentTimeMillis()
        }
    }
    val timeline = rememberScrollState()
    val timeFormat = remember { DateFormat.getTimeInstance(DateFormat.SHORT) }
    val nowOffset: Dp = slotWidth * ((now - liveTv.windowStartMs).toFloat() / (slotMinutes * 60_000f))

    Column(
        Modifier.fillMaxSize()
            .windowInsetsPadding(WindowInsets.safeDrawing.only(WindowInsetsSides.Horizontal))
            .verticalScroll(rememberScrollState())
            .padding(chrome),
    ) {
        Row(Modifier.height(rowHeight / 2)) {
            Box(Modifier.width(channelColumn))
            Row(Modifier.horizontalScroll(timeline)) {
                repeat(slots) { i ->
                    Text(
                        timeFormat.format(Date(liveTv.windowStartMs + i * slotMinutes * 60_000L)),
                        style = MaterialTheme.typography.labelMedium,
                        color = palette.textSecondary,
                        modifier = Modifier.width(slotWidth).padding(start = spacing.quarter),
                    )
                }
            }
        }
        channels.forEach { channel ->
            Row(Modifier.height(rowHeight)) {
                Column(Modifier.width(channelColumn).fillMaxHeight().background(palette.surface1).padding(spacing.quarter), verticalArrangement = Arrangement.Center) {
                    channel.vcn?.let { Text(it, style = MaterialTheme.typography.labelMedium, color = palette.textTertiary) }
                    Text(channel.callSign ?: channel.title, style = MaterialTheme.typography.labelLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
                }
                Box(Modifier.horizontalScroll(timeline).width(slotWidth * slots).fillMaxHeight()) {
                    cells[channel.id].orEmpty().forEach { cell ->
                        val live = cell.airing.startsAtMs <= now && now < cell.airing.endsAtMs
                        Box(
                            Modifier
                                .offset(x = slotWidth * cell.startSlot)
                                .width(slotWidth * cell.spanSlots)
                                .fillMaxHeight()
                                .padding(spacing.quarter / 2)
                                .clip(Multiplex.tileShape)
                                .background(if (live) palette.surface4 else palette.surface2)
                                .clickable(enabled = live) { onTune(cell.airing, channel) }
                                .padding(spacing.quarter),
                        ) {
                            Text(cell.airing.title, style = MaterialTheme.typography.labelLarge, color = if (live) palette.textPrimary else palette.textSecondary, maxLines = 2, overflow = TextOverflow.Ellipsis)
                        }
                    }
                    Box(Modifier.offset(x = nowOffset).width(MultiplexTokens.Primitive.EpgNowLineWidthPx.dp).fillMaxHeight().background(palette.live))
                }
            }
        }
    }
}

private const val NOW_LINE_REFRESH_MS = 60_000L
