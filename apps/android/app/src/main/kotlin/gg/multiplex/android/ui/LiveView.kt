package gg.multiplex.android.ui

import android.os.SystemClock
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.ui.primitives.formatClock
import gg.multiplex.android.ui.screens.Guide
import gg.multiplex.android.ui.screens.rememberGuide
import gg.multiplex.core.media.Channel
import gg.multiplex.core.media.EpgAiring
import gg.multiplex.core.media.EpgGrid
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.playback.Skip
import kotlinx.coroutines.delay

/** What a player says about a channel. Without the program's times there is no [fraction] and nothing [left]. */
internal data class LiveView(val title: String, val detail: String?, val fraction: Float?, val left: String?, val label: String) {
    companion object {
        /** Every stream runs a little behind its server; only a pause or a skip puts it this far back. */
        private const val PAUSED_BEHIND_MS = 60_000L

        /**
         * [channel] at [momentMs] of its broadcast, seen at [nowMs]. The guide's own times decide:
         * the tuned session names what was on when it opened, in a window of its own. [newest] says the
         * player is as near live as it gets.
         */
        fun of(channel: Channel, guide: List<EpgAiring>, momentMs: Long, nowMs: Long, newest: Boolean = true): LiveView {
            val name = listOfNotNull(channel.vcn, channel.title).joinToString(" ")
            val behind = nowMs - momentMs
            val label = if (!newest || behind > PAUSED_BEHIND_MS) "${formatClock(behind)} behind live" else "LIVE"
            val airing = EpgGrid.airing(guide, channel.id, momentMs) ?: return LiveView(name, null, null, null, label)
            val program = airing.program
            val episode = program?.takeIf { it.grandparentTitle != null }?.let {
                listOfNotNull(MediaFormat.episodeCode(it.parentIndex, it.index), it.title).joinToString(" · ")
            }
            return LiveView(
                title = program?.let(MediaFacts::title) ?: airing.title,
                detail = listOfNotNull(name, episode).joinToString(" · "),
                fraction = if (airing.isTimed) (momentMs - airing.startsAtMs).toFloat() / (airing.endsAtMs - airing.startsAtMs) else null,
                left = if (airing.isTimed) "-${formatClock(airing.endsAtMs - momentMs)}" else null,
                label = label,
            )
        }
    }
}

/** What the channel playing shows right now; null when what plays is not one. */
@Composable
internal fun rememberLiveView(status: PlaybackStatus.Active, viewModel: AppViewModel): LiveView? {
    val live by viewModel.liveChannel.collectAsStateWithLifecycle()
    val playing = live?.takeIf { status.nowPlaying.live } ?: return null
    var now by remember { mutableLongStateOf(System.currentTimeMillis()) }
    LaunchedEffect(Unit) {
        while (true) {
            delay(TICK_MS)
            now = System.currentTimeMillis()
        }
    }
    // A channel left on outlasts the listings it was opened with.
    val guide = rememberGuide(playing.server, now) { viewModel.liveTv(playing.server) }
    val elapsed = SystemClock.elapsedRealtime()
    val newest = status.skipTarget(Skip.Forward, elapsed) == null
    return LiveView.of(playing.channel, (guide as? Guide.Ready)?.tv?.guide.orEmpty(), status.broadcastAt(now, elapsed), now, newest)
}

private const val TICK_MS = 1_000L
