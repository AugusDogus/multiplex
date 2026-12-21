package gg.multiplex.core.tear

import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.longOrNull
import kotlinx.serialization.json.put
import kotlinx.serialization.json.putJsonArray
import java.io.BufferedReader
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.InputStreamReader
import java.io.OutputStream
import java.io.PrintStream

/** Why the serve loop could not run at all; the message names the channel and what to fix. */
internal class ChannelError(message: String) : Exception(message)

/** The request and reply streams Tear handed this process. */
internal class Channel(val input: BufferedReader, val output: OutputStream) {
    companion object {
        /**
         * `TEAR_CHANNEL_FDS=3,4`: Tear passes two pipe descriptors. The JVM cannot adopt a raw
         * descriptor, but on Linux and macOS `/dev/fd/N` reopens the same pipe with no JNI.
         * Without the variable the host serves stdin and stdout, for driving it by hand.
         */
        fun fromEnvironment(env: (String) -> String? = System::getenv): Channel {
            val fds = env("TEAR_CHANNEL_FDS") ?: return Channel(System.`in`.bufferedReader(), System.out)
            val parts = fds.split(',').map { it.trim().toIntOrNull() }
            val read = parts.getOrNull(0)
            val write = parts.getOrNull(1)
            if (parts.size != 2 || read == null || write == null) {
                throw ChannelError("TEAR_CHANNEL_FDS is \"$fds\", not two descriptors like \"3,4\"; tear sets it when it starts a host.")
            }
            return try {
                Channel(BufferedReader(InputStreamReader(FileInputStream("/dev/fd/$read"), Charsets.UTF_8)), FileOutputStream("/dev/fd/$write"))
            } catch (e: java.io.IOException) {
                throw ChannelError("Could not open tear's channel descriptors $read and $write through /dev/fd (${e.message}); this host needs Linux or macOS.")
            }
        }
    }
}

/**
 * Serves [models] until Tear hangs up. Single-threaded: every hook runs on the calling thread,
 * one request at a time, so a trial needs no locks and replays byte for byte.
 */
internal class TearServeLoop(private val models: List<TearModel>, private val channel: Channel) {
    private class Session(val model: TearModel, val trial: TearTrial, val node: String) {
        var nowNs: ULong = 0uL
        val round = mutableListOf<Pair<Long, JsonElement>>()
        var roundSize = 0
    }

    private val json = Json { ignoreUnknownKeys = true }
    private var session: Session? = null

    /** Returns normally at end of input; a broken frame is logged on stderr and ends the loop. */
    fun run() {
        while (true) {
            val line = channel.input.readLine() ?: return
            if (line.isBlank()) continue
            val request = try {
                json.parseToJsonElement(line).jsonObject
            } catch (e: IllegalArgumentException) {
                System.err.println("tear host: malformed request frame (${e.message}); stopping.")
                return
            }
            val id = request["id"]?.jsonPrimitive?.longOrNull
            if (id == null) {
                System.err.println("tear host: a request without an id; stopping.")
                return
            }
            handle(id, request)
        }
    }

    private fun write(frame: String) {
        channel.output.write(frame.toByteArray(Charsets.UTF_8))
        channel.output.flush()
    }

    private fun bare(id: Long, kind: String, message: String) =
        write(Replies.encode(id, Replies.Outcome.Failed(Replies.error(kind, message)), node = null, nowNs = null))

    private fun reply(open: Session, id: Long, outcome: Replies.Outcome, events: Boolean = true, labels: List<String> = emptyList()) {
        val taken = if (events) open.trial.takeEvents() else emptyList()
        write(Replies.encode(id, outcome, open.node, open.nowNs, taken, labels = labels))
    }

    private fun failure(error: Throwable): Replies.Outcome.Failed = Replies.Outcome.Failed(
        when (error) {
            is TearAssertion -> Replies.assertion(error)
            else -> Replies.error("defect", error.message ?: error.toString(), error.stackTraceToString())
        },
    )

    private fun JsonObject.string(key: String): String? = (this[key] as? JsonPrimitive)?.contentOrNull

    private fun JsonObject.ulong(key: String): ULong? = string(key)?.toULongOrNull()

    private fun handle(id: Long, request: JsonObject) {
        val op = request.string("op")
        val open = session
        if (op != "act" && open != null && open.round.isNotEmpty()) {
            bare(id, "protocol", "a round of ${open.roundSize} acts got only ${open.round.size} before '$op'")
            open.round.clear()
            return
        }
        when (op) {
            "describe" -> write(
                Replies.encode(
                    id,
                    Replies.Outcome.Result(buildJsonObject { putJsonArray("tests") { models.forEach { add(it.info.toJson("main")) } } }),
                    node = null,
                    nowNs = null,
                ),
            )
            "open" -> open(id, request)
            null -> bare(id, "protocol", "a request without an op")
            else -> {
                if (open == null) return bare(id, "not-open", "a trial starts with 'open' (got $op id $id)")
                request.ulong("nowNs")?.let { open.nowNs = maxOf(open.nowNs, it) }
                when (op) {
                    "choices" -> runCatching { open.trial.choices() }.fold(
                        { reply(open, id, Replies.Outcome.Result(buildJsonObject { put("choices", JsonArray(it)) })) },
                        { reply(open, id, failure(it)) },
                    )
                    "act" -> act(open, id, request)
                    "check" -> runCatching { open.trial.check() }.fold(
                        { reply(open, id, Replies.Outcome.Plain, labels = it) },
                        { reply(open, id, failure(it)) },
                    )
                    "reply", "turn" -> reply(open, id, Replies.Outcome.Plain)
                    "settle" -> reply(open, id, Replies.Outcome.Result(open.trial.snapshot()))
                    "evict" -> bare(id, "protocol", "a single-node host's node isn't evicted")
                    "close" -> {
                        session = null
                        open.trial.close()
                        reply(open, id, Replies.Outcome.Plain)
                    }
                    else -> bare(id, "protocol", "unknown op '$op'")
                }
            }
        }
    }

    private fun open(id: Long, request: JsonObject) {
        if (session != null) return bare(id, "protocol", "the trial is already open")
        val nodes = request["nodes"]?.jsonArray?.mapNotNull { (it as? JsonPrimitive)?.contentOrNull }.orEmpty()
        val node = nodes.singleOrNull() ?: return bare(id, "unknown-node", "a single-node host holds one node, but open names ${nodes.size}")
        val name = request.string("test")
        val model = when {
            !name.isNullOrEmpty() -> models.firstOrNull { it.info.id == name }
                ?: return bare(id, "protocol", "no test named '$name' (this host serves: ${models.joinToString { it.info.id }})")
            models.size == 1 -> models[0]
            else -> return bare(id, "protocol", "the host serves ${models.size} tests: open must name one with 'test'")
        }
        val seed = request.ulong("seed") ?: 0uL
        val nowNs = request.ulong("nowNs") ?: 0uL
        val bug = request.string("bug")
        val trial = try {
            model.open(seed, bug)
        } catch (e: Throwable) {
            return write(Replies.encode(id, failure(e), node, nowNs))
        }
        val opened = Session(model, trial, node).also { it.nowNs = nowNs }
        session = opened
        // The boot check runs at open, like Tear's own helpers, so boot labels count too.
        runCatching { trial.check() }.fold(
            { reply(opened, id, Replies.Outcome.Plain, labels = it) },
            { reply(opened, id, failure(it)) },
        )
    }

    private fun act(open: Session, id: Long, request: JsonObject) {
        val action = request["action"] ?: return bare(id, "protocol", "act needs an action")
        val calls = request["schedules"]?.let { it as? JsonObject }?.get("runtime")?.let { it as? JsonObject }
            ?.get("calls")?.jsonPrimitive?.longOrNull?.toInt() ?: 1
        val concurrency = open.model.info.concurrency ?: 1
        if (calls > 1 && calls > concurrency) {
            return bare(id, "protocol", "a round of $calls acts exceeds test \"${open.model.info.id}\"'s concurrency: $concurrency")
        }
        if (calls > 1 || open.round.isNotEmpty()) {
            if (open.round.isEmpty()) open.roundSize = calls
            open.round += id to action
            if (open.round.size < open.roundSize) return
        } else {
            open.round += id to action
        }
        val queued = open.round.toList()
        open.round.clear()
        try {
            val results = open.trial.act(queued.map { it.second })
            queued.forEachIndexed { index, (requestId, _) ->
                reply(open, requestId, Replies.Outcome.Result(results.getOrElse(index) { JsonNull }), events = index == 0)
            }
        } catch (e: Throwable) {
            val outcome = failure(e)
            queued.forEachIndexed { index, (requestId, _) -> reply(open, requestId, outcome, events = index == 0) }
        }
    }
}

/** Entry point for `tear test --host`: serves both Android models over Tear's channel. */
fun main() {
    val channel = try {
        Channel.fromEnvironment()
    } catch (e: ChannelError) {
        System.err.println("tear host: ${e.message}")
        kotlin.system.exitProcess(1)
    }
    // Nothing the app prints may reach the channel when it is stdout.
    if (channel.output === System.out) System.setOut(PrintStream(System.err, true))
    TearServeLoop(listOf(AndroidSyncPlayModel, AndroidTrackSelectionModel), channel).run()
}
