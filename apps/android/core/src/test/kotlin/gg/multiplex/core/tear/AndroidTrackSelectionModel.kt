package gg.multiplex.core.tear

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Part
import gg.multiplex.core.media.Stream
import gg.multiplex.core.media.StreamSelection
import gg.multiplex.core.media.withSelection
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.playback.DecoderSupport
import gg.multiplex.core.playback.PlaybackIntent
import gg.multiplex.core.playback.PlaybackPlanner
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.TrackSwitchCoordinator
import gg.multiplex.core.playback.TrackSwitchCoordinator.ServerSelection
import gg.multiplex.core.playback.TrackSwitchCoordinator.Ticket
import gg.multiplex.core.playback.Viewport
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.longOrNull
import kotlinx.serialization.json.put
import okhttp3.HttpUrl.Companion.toHttpUrl

/**
 * `android-track-selection`: audio, subtitle and quality switches driven through the real
 * [TrackSwitchCoordinator] (the ordering the Android `TrackSwitcher` uses), [StreamSelection] and
 * [PlaybackPlanner], against a fake PMS whose `PUT /library/parts/{id}` answers are chosen by Tear:
 * saved, refused, or lost after Plex applied them. A transcode reads the selection PMS holds when
 * it starts, so a stream planned before its selection is saved shows the wrong tracks.
 *
 * Planted bug `replan-without-saved-selection` re-plans a pick whose save failed anyway.
 */
internal object AndroidTrackSelectionModel : TearModel {
    const val BUG = "replan-without-saved-selection"

    override val info = TestInfo(
        id = "android-track-selection",
        description = "Real Android StreamSelection, PlaybackPlanner and TrackSwitchCoordinator against a fake PMS with failing and lost saves",
        maxSteps = 24,
        bug = BUG,
        cover = listOf(
            Cover("native-switch", 30.0),
            Cover("replan-switch", 30.0),
            Cover("audio-transcode", 10.0),
            Cover("burned-subtitle", 10.0),
            Cover("save-failed", 30.0),
            Cover("local-only-switch", 10.0),
            Cover("superseded-before-save", 30.0),
            Cover("superseded-after-save", 30.0),
            Cover("quality-barrier", 20.0),
            Cover("reconcile-restore", 2.0),
        ),
    )

    override fun open(seed: ULong, bug: String?): TearTrial = Trial(bug == BUG)

    private val identity = ClientIdentity("tear-android")
    private val server = VerifiedServer("Den", "machine-1", "https://lan.plex.direct:32400", "secret", local = true, relay = false)
    private val decoders = DecoderSupport { _, _, _ -> true }
    private val AUDIO = listOf(
        Stream(id = 11, streamType = 2, codec = "eac3", languageCode = "eng", default = true),
        Stream(id = 12, streamType = 2, codec = "aac", languageCode = "eng"),
        Stream(id = 13, streamType = 2, codec = "truehd", languageCode = "jpn"),
    )
    private val SUBTITLES = listOf(
        Stream(id = 21, streamType = 3, codec = "srt", languageCode = "eng"),
        Stream(id = 22, streamType = 3, codec = "pgs", languageCode = "eng"),
        Stream(id = 23, streamType = 3, codec = "srt", format = "srt", key = "/library/streams/23", languageCode = "eng"),
        Stream(id = 24, streamType = 3, codec = "pgs", format = "pgs", key = "/library/streams/24", languageCode = "jpn"),
    )
    private val MOVIE = MediaItem(
        ratingKey = "1",
        key = "/library/metadata/1",
        type = "movie",
        title = "Heat",
        duration = 6_000_000,
        media = listOf(MediaInfo(container = "mkv", parts = listOf(Part("/library/parts/77/file.mkv", "mkv", id = 77, streams = AUDIO + SUBTITLES)))),
    )

    /** How a plan reaches the screen; two plans with the same delivery can switch tracks in place. */
    private data class Delivery(val direct: Boolean, val burned: Long?, val audioTranscode: Boolean)

    private data class Playing(val selection: StreamSelection, val intent: PlaybackIntent, val transcoderReads: StreamSelection) {
        val delivery: Delivery
            get() = when (intent) {
                is PlaybackIntent.Hls -> Delivery(false, intent.burnedSubtitleStreamId, intent.url.toHttpUrl().queryParameter("directStreamAudio") == "0")
                else -> Delivery(true, null, false)
            }

        /** The tracks on screen: a transcode mixes the audio and burns the subtitle PMS held when it started. */
        val shown: StreamSelection
            get() = delivery.let { delivery ->
                if (delivery.direct) {
                    selection
                } else {
                    StreamSelection(transcoderReads.audioStreamId, if (delivery.burned != null) transcoderReads.subtitleStreamId else selection.subtitleStreamId)
                }
            }
    }

    private sealed interface Request {
        fun applyTo(current: StreamSelection): StreamSelection

        data class Audio(val id: Long) : Request {
            override fun applyTo(current: StreamSelection) = current.copy(audioStreamId = id)
        }

        data class Subtitle(val id: Long?) : Request {
            override fun applyTo(current: StreamSelection) = current.copy(subtitleStreamId = id)
        }
    }

    private sealed interface Op {
        val ticket: Ticket

        data class Pick(override val ticket: Ticket, val request: Request) : Op
        data class Quality(override val ticket: Ticket, val quality: PlaybackQuality) : Op
    }

    /** The one `PUT` in flight; saves run one at a time, as `TrackSwitcher`'s mutex orders them. */
    private sealed interface InFlight {
        val ticket: Ticket
        val session: TrackSwitchCoordinator.Session

        data class Save(
            override val ticket: Ticket,
            override val session: TrackSwitchCoordinator.Session,
            val next: StreamSelection,
            val inPlace: Boolean,
            val previous: ServerSelection?,
        ) : InFlight

        /** Re-saves the committed selection, then optionally re-plans at [quality]. */
        data class Reconcile(
            override val ticket: Ticket,
            override val session: TrackSwitchCoordinator.Session,
            val quality: PlaybackQuality?,
        ) : InFlight
    }

    private enum class Outcome { Saved, Refused, Lost }

    private class Trial(private val plantBug: Boolean) : TearTrial {
        private val order = TrackSwitchCoordinator()
        private var quality = PlaybackQuality.Original
        private var persisted = StreamSelection(11, null)
        private var committed = persisted
        private var sessions = 0
        private var playing: Playing
        private val queue = ArrayDeque<Op>()
        private var inFlight: InFlight? = null
        private val labels = linkedSetOf<String>()

        init {
            playing = Playing(committed, plan(committed, quality), persisted)
            order.track(committed)
        }

        private fun plan(selection: StreamSelection, quality: PlaybackQuality): PlaybackIntent =
            when (val planned = PlaybackPlanner.plan(identity, server, MOVIE.withSelection(selection), decoders, 0, Viewport(1f, 1f), quality, newSession = { "s-${++sessions}" })) {
                is PlexResult.Ok -> planned.value
                is PlexResult.Err -> throw TearAssertion("plan", "PlaybackPlanner refused $selection at $quality: ${planned.error.message}")
            }

        private fun deliveryOf(intent: PlaybackIntent) = Playing(committed, intent, persisted).delivery

        /** Starts a new stream for [selection]; the transcoder reads whatever PMS holds right now. */
        private fun replan(selection: StreamSelection, at: PlaybackQuality) {
            playing = Playing(selection, plan(selection, at), persisted)
            quality = at
            val delivery = playing.delivery
            if (delivery.audioTranscode) labels += "audio-transcode"
            if (delivery.burned != null) labels += "burned-subtitle"
        }

        /** In place when the delivery is unchanged and a transcode keeps its mixed audio. */
        private fun inPlace(next: StreamSelection): Boolean {
            val nextDelivery = deliveryOf(plan(next, quality))
            val current = playing.delivery
            return nextDelivery == current && (current.direct || next.audioStreamId == playing.selection.audioStreamId)
        }

        private fun pump() {
            while (inFlight == null) {
                val op = queue.removeFirstOrNull() ?: return
                if (!order.isCurrent(op.ticket)) {
                    labels += "superseded-before-save"
                    continue
                }
                when (op) {
                    is Op.Pick -> {
                        val next = op.request.applyTo(committed)
                        inFlight = InFlight.Save(op.ticket, order.session(), next, inPlace(next), order.server)
                    }
                    is Op.Quality -> if (order.isConfirmed(committed)) {
                        replan(committed, op.quality)
                        labels += "quality-barrier"
                    } else {
                        inFlight = InFlight.Reconcile(op.ticket, order.session(), op.quality)
                    }
                }
            }
        }

        private fun respond(outcome: Outcome): Boolean {
            val flight = inFlight ?: return false
            inFlight = null
            val target = when (flight) {
                is InFlight.Save -> flight.next
                is InFlight.Reconcile -> committed
            }
            if (outcome != Outcome.Refused) persisted = target
            order.recordSave(flight.session, target, saved = outcome == Outcome.Saved)
            when (flight) {
                is InFlight.Save -> settleSave(flight, outcome)
                is InFlight.Reconcile -> if (flight.quality != null && outcome == Outcome.Saved && order.isCurrent(flight.ticket)) {
                    replan(committed, flight.quality)
                    labels += "quality-barrier"
                }
            }
            pump()
            return true
        }

        private fun settleSave(flight: InFlight.Save, outcome: Outcome) {
            if (order.isStale(flight.ticket, inPlace = flight.inPlace)) {
                labels += "superseded-after-save"
                return
            }
            val localOnly = outcome == Outcome.Lost && flight.inPlace
            when {
                outcome == Outcome.Saved || localOnly -> {
                    committed = flight.next
                    if (flight.inPlace) {
                        playing = playing.copy(selection = flight.next)
                        labels += if (localOnly) "local-only-switch" else "native-switch"
                    } else {
                        replan(flight.next, quality)
                        labels += "replan-switch"
                    }
                }
                plantBug && !flight.inPlace -> {
                    labels += "save-failed"
                    committed = flight.next
                    replan(flight.next, quality)
                }
                else -> {
                    labels += "save-failed"
                    // An earlier superseded pick may have changed Plex; put the playing selection back.
                    val previous = flight.previous
                    if (previous is ServerSelection.Confirmed && previous.selection != committed) {
                        inFlight = InFlight.Reconcile(flight.ticket, order.session(), quality = null)
                        labels += "reconcile-restore"
                    }
                }
            }
        }

        override fun act(actions: List<JsonElement>): List<JsonElement> = actions.map { apply(it.jsonObject) }

        private fun apply(action: JsonObject): JsonElement {
            action["Pick"]?.jsonObject?.let { pick ->
                val request = when {
                    pick.containsKey("audio") -> Request.Audio(pick["audio"]?.jsonPrimitive?.longOrNull ?: 11)
                    pick.containsKey("subtitle") -> Request.Subtitle(pick["subtitle"]?.jsonPrimitive?.longOrNull)
                    else -> Request.Subtitle(null)
                }
                queue += Op.Pick(order.pick(), request)
                pump()
                return JsonNull
            }
            action["Quality"]?.jsonObject?.let { body ->
                val name = body["quality"]?.jsonPrimitive?.contentOrNull
                val target = PlaybackQuality.entries.firstOrNull { it.name == name } ?: PlaybackQuality.Original
                queue += Op.Quality(order.barrier(), target)
                pump()
                return JsonNull
            }
            action["Respond"]?.jsonObject?.let { body ->
                val outcome = when (body["outcome"]?.jsonPrimitive?.contentOrNull) {
                    "refused" -> Outcome.Refused
                    "lost" -> Outcome.Lost
                    else -> Outcome.Saved
                }
                return JsonPrimitive(respond(outcome))
            }
            throw TearAssertion("action", "unknown action $action")
        }

        override fun check(): List<String> {
            val server = order.server
            if (server is ServerSelection.Confirmed && server.selection != persisted) {
                throw TearAssertion(
                    "server-bookkeeping",
                    "the coordinator believes Plex holds ${server.selection}, but Plex holds $persisted",
                    JsonPrimitive(persisted.toString()),
                    JsonPrimitive(server.selection.toString()),
                )
            }
            if (inFlight == null && queue.isEmpty()) {
                if (playing.shown != committed) {
                    throw TearAssertion(
                        "shown-matches-committed",
                        "the menu shows $committed but the stream plays ${playing.shown} (the transcoder read ${playing.transcoderReads})",
                        JsonPrimitive(committed.toString()),
                        JsonPrimitive(playing.shown.toString()),
                    )
                }
                val fresh = deliveryOf(plan(committed, quality))
                if (fresh != playing.delivery) {
                    throw TearAssertion("plan-fresh", "the stream is delivered as ${playing.delivery}, but $committed at $quality plans $fresh")
                }
            }
            return labels.toList().also { labels.clear() }
        }

        override fun choices(): List<JsonObject> = listOf(
            Gen.choice("PickAudio", Gen.obj("Pick" to Gen.obj("audio" to Gen.element(AUDIO.map { JsonPrimitive(it.id) }))), weight = 2),
            Gen.choice("PickSubtitle", Gen.obj("Pick" to Gen.obj("subtitle" to Gen.element(SUBTITLES.map { JsonPrimitive(it.id) }))), weight = 2),
            Gen.exact(buildJsonObject { put("Pick", buildJsonObject { put("subtitlesOff", true) }) }, weight = 1),
            Gen.choice("Quality", Gen.obj("Quality" to Gen.obj("quality" to Gen.element(PlaybackQuality.entries.map { JsonPrimitive(it.name) }))), weight = 1),
            Gen.choice(
                "Respond",
                Gen.obj("Respond" to Gen.obj("outcome" to Gen.frequency(3 to Gen.constant("saved"), 1 to Gen.constant("refused"), 1 to Gen.constant("lost")))),
                weight = if (inFlight != null) 6 else 1,
            ),
        )

        override fun snapshot(): JsonElement = buildJsonObject {
            put("quality", quality.name)
            put("committed", committed.toString())
            put("persisted", persisted.toString())
            put("shown", playing.shown.toString())
            put("inFlight", inFlight != null)
            put("queued", queue.size)
        }
    }
}
