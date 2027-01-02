package gg.multiplex.android.ui.tv

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowForward
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import gg.multiplex.android.RoomMedia
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.tileTitle
import gg.multiplex.android.ui.screens.Avatar
import gg.multiplex.android.ui.screens.WATCH_TOGETHER
import gg.multiplex.android.ui.screens.canMark
import gg.multiplex.android.ui.screens.initials
import gg.multiplex.android.ui.screens.roomParticipants
import gg.multiplex.android.ui.screens.shortStatus
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discover.WatchlistItem
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Channel
import gg.multiplex.core.media.Dvr
import gg.multiplex.core.media.EpgAiring
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.offline.DownloadTicket
import gg.multiplex.core.together.Participant
import gg.multiplex.core.together.Room
import gg.multiplex.tokens.MultiplexTokens

/** One card on a shelf, by what pressing it opens. */
internal sealed interface TvCardModel {
    val key: String
    val shape: CardShape
    val label: String
    val lines: List<String> get() = emptyList()
    val server: VerifiedServer?
    val image: String?

    /** What the title block says while this card is focused; null leaves it to the page. */
    val stage: TvStage?

    /** A title. [siblings] are what plays or browses along with it. */
    data class Title(
        override val server: VerifiedServer,
        val item: MediaItem,
        override val shape: CardShape = CardShape.of(item.type),
        val siblings: List<MediaItem> = listOf(item),
        /** Overrides the caption lines, such as a season's episode count. */
        val captions: List<String>? = null,
        /** The key within its shelf, for shelves that mix servers. */
        override val key: String = item.ratingKey,
        /** Whether the page already says what this belongs to, so a season is "Season 2" rather than its show. */
        val ownName: Boolean = false,
    ) : TvCardModel {
        override val label: String get() = if (ownName) item.title else tileTitle(MediaFacts.title(item))
        override val lines: List<String> get() = captions ?: MediaFacts.cardLines(item)
        override val image: String? get() = if (shape == CardShape.Still) still(item) else MediaFacts.poster(item)
        override val stage: TvStage get() = TvStage.of(server, item)
    }

    /** An open Watch Together room, with who is in it. */
    data class OpenRoom(val room: Room, val media: RoomMedia?, val people: List<Participant>, val joined: Boolean, val opening: Boolean) : TvCardModel {
        override val key: String get() = "room:${room.id}"
        override val shape: CardShape get() = CardShape.Still
        override val server: VerifiedServer? get() = media?.server
        override val label: String get() = media?.let { MediaFacts.title(it.item) } ?: room.title.ifBlank { WATCH_TOGETHER }
        private val names: String get() = roomParticipants(people.map { it.name })
        override val lines: List<String> get() = listOf(names)
        override val image: String? get() = media?.let { still(it.item) }
        override val stage: TvStage
            get() = (media?.let { TvStage.of(it.server, it.item) } ?: TvStage(null, label)).copy(subtitle = names)
    }

    /** A Watchlist title, by the picture Discover has of it. [owned] is what this server has of it, once that is known. */
    data class Listed(override val server: VerifiedServer, val entry: WatchlistItem, val owned: MediaItem? = null) : TvCardModel {
        override val key: String get() = "listed:${entry.ratingKey}"
        override val shape: CardShape get() = CardShape.Poster
        override val label: String get() = entry.title
        override val lines: List<String> get() = listOfNotNull(entry.year?.toString())
        override val image: String? get() = entry.thumb
        override val stage: TvStage get() = TvStage(server, entry.title, facts = listOfNotNull(entry.year?.toString()), art = entry.art)
    }

    /** What a channel is showing now. */
    data class OnAir(override val server: VerifiedServer, val dvr: Dvr, val channel: Channel, val airing: EpgAiring, val left: String, val progress: Float, val tuning: Boolean) : TvCardModel {
        override val key: String get() = "air:${channel.id}"
        override val shape: CardShape get() = CardShape.Still
        override val label: String get() = airing.program?.let(MediaFacts::title) ?: airing.title
        override val lines: List<String> get() = listOf("${channel.title} · $left")
        override val image: String? get() = airing.program?.let(::still) ?: channel.thumb
        override val stage: TvStage get() = airingStage(server, channel, airing, left)
    }

    /** A download that is under way, waiting or stopped. */
    data class Unfinished(override val server: VerifiedServer?, val ticket: DownloadTicket, val state: DownloadState) : TvCardModel {
        private val item: MediaItem get() = ticket.record.item
        override val key: String get() = "unfinished:${ticket.key}"
        override val shape: CardShape get() = CardShape.of(item.type)
        override val label: String get() = MediaFacts.title(item)
        override val lines: List<String> get() = listOf(shortStatus(state))
        override val image: String? get() = MediaFacts.poster(item)
        override val stage: TvStage? get() = server?.let { TvStage.of(it, item) }
    }

    data class Person(override val server: VerifiedServer, val name: String, val role: String?, override val image: String?, val page: TvPage?, override val key: String) : TvCardModel {
        override val shape: CardShape get() = CardShape.Person
        override val label: String get() = name
        override val lines: List<String> get() = listOfNotNull(role?.takeIf(String::isNotBlank))
        override val stage: TvStage? get() = null
    }

    /** The end of a shelf that holds only the first of many. */
    data class More(override val server: VerifiedServer, val title: String, val path: String, override val shape: CardShape) : TvCardModel {
        override val key: String get() = "more"
        override val label: String get() = "View All"
        override val image: String? get() = null
        override val stage: TvStage get() = TvStage(server, title)
    }

    companion object {
        /** A wide picture of [item]: an episode's own still, or a film's backdrop. */
        fun still(item: MediaItem): String? = if (item.type == "episode" || item.type == "clip") item.thumb ?: item.art else item.art ?: item.thumb
    }
}

/** The title block of a program: what it is, then its channel and how long it has left. */
internal fun airingStage(server: VerifiedServer, channel: Channel, airing: EpgAiring, whenLine: String): TvStage {
    val facts = listOfNotNull(channel.title, whenLine)
    val program = airing.program ?: return TvStage(server, airing.title, facts = facts, art = channel.thumb)
    val code = MediaFormat.episodeCode(program.parentIndex, program.index).takeIf { program.type == "episode" }
    return TvStage.of(server, program).copy(facts = facts + listOfNotNull(code))
}

@Composable
internal fun TvModelCard(spot: FocusSpot, card: TvCardModel, captioned: Boolean, onOpen: () -> Unit, onOptions: () -> Unit, width: Dp = card.shape.width) {
    val item = (card as? TvCardModel.Title)?.item
    // Something being watched again is on its way through, whatever it was before.
    val resuming = item?.progress?.takeIf { it > 0f }
    val hasOptions = when (card) {
        is TvCardModel.Title -> canMark(card.item)
        is TvCardModel.Listed -> card.owned != null
        is TvCardModel.OpenRoom -> !card.joined
        else -> false
    }
    TvCard(
        spot,
        card.label,
        card.shape,
        serverImage(card.server, card.image, width, width / card.shape.aspect.ratio),
        onClick = onOpen,
        width = width,
        onOptions = onOptions.takeIf { hasOptions },
        lines = card.lines,
        captioned = captioned,
        progress = when (card) {
            is TvCardModel.OnAir -> card.progress
            is TvCardModel.Title -> resuming
            is TvCardModel.Unfinished -> card.state.progress
            else -> null
        },
        watched = item?.isWatched == true && resuming == null && card.shape == CardShape.Still,
    ) {
        when (card) {
            is TvCardModel.OpenRoom -> {
                People(card.people, Modifier.align(Alignment.BottomStart))
                if (card.opening) Working("Joining ${card.label}")
            }
            is TvCardModel.OnAir -> if (card.tuning) Working("Tuning ${card.channel.title}")
            is TvCardModel.Person -> if (card.image == null) Initials(card.name)
            is TvCardModel.More -> ViewAll(card.title)
            else -> Unit
        }
    }
}

/** A spinner over the artwork that was pressed. */
@Composable
internal fun Working(label: String) {
    Box(Modifier.fillMaxSize().background(Multiplex.palette.canvas.copy(alpha = MultiplexTokens.Primitive.SheetScrimOpacity)).padding(Tv.gap * 2).semantics { contentDescription = label }, contentAlignment = Alignment.Center) {
        BusySpinner(Modifier.size(Tv.gap * 2))
    }
}

@Composable
private fun Initials(name: String) {
    Box(Modifier.fillMaxSize().background(Multiplex.palette.surface3), contentAlignment = Alignment.Center) {
        Text(initials(name), Modifier.padding(Tv.gap * 2), style = MaterialTheme.typography.headlineLarge, color = Multiplex.palette.textSecondary, maxLines = 1)
    }
}

@Composable
private fun ViewAll(title: String) {
    Column(Modifier.fillMaxSize().background(Multiplex.palette.surface2).padding(Tv.half), horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(Tv.half, Alignment.CenterVertically)) {
        Icon(Icons.AutoMirrored.Filled.ArrowForward, null, Modifier.size(Tv.gap * 2))
        Text("View All", style = MaterialTheme.typography.titleSmall, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

private const val MAX_FACES = 5

/** Everyone in a room, as overlapping faces over the bottom of its picture. */
@Composable
private fun People(people: List<Participant>, modifier: Modifier) {
    val canvas = Multiplex.palette.canvas
    Row(
        modifier.fillMaxWidth().background(Brush.verticalGradient(listOf(canvas.copy(alpha = 0f), canvas.copy(alpha = MultiplexTokens.Primitive.HeroScrimOpacity)))).padding(Tv.half + Tv.quarter),
        horizontalArrangement = Arrangement.spacedBy(-Tv.half),
    ) {
        people.take(MAX_FACES).forEach { Avatar(it.name, it.thumb, Tv.railItem, Modifier.background(canvas, CircleShape).padding(Tv.quarter / 4)) }
    }
}
