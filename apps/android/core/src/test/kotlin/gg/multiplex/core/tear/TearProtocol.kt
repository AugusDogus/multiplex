package gg.multiplex.core.tear

import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.add
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put
import kotlinx.serialization.json.putJsonArray
import kotlinx.serialization.json.putJsonObject

/**
 * The subset of Tear's JSON-lines host protocol v4 a single-node local host needs: `describe`,
 * `open`, `choices`, `act` (including concurrent rounds), `reply`, `check`, `settle`, `turn` and
 * `close`. Replies carry every envelope field, in the order Tear's own helpers write them.
 */
internal const val PROTOCOL_VERSION = 4

/** A test assertion; the reply fails with `error.kind = "assert"` and this as its failure. */
internal class TearAssertion(
    val name: String,
    override val message: String,
    val expected: JsonElement? = null,
    val observed: JsonElement? = null,
) : Exception(message)

/** A coverage requirement: [label] must be collected by at least [minPercent]% of passing trials. */
internal data class Cover(val label: String, val minPercent: Double)

internal data class TestInfo(
    val id: String,
    val description: String,
    val maxSteps: Int,
    val bug: String,
    val concurrency: Int? = null,
    val cover: List<Cover>,
) {
    fun toJson(host: String): JsonObject = buildJsonObject {
        put("id", id)
        put("description", description)
        put("maxSteps", maxSteps)
        put("bug", bug)
        putJsonArray("hosts") { add(host) }
        concurrency?.let { put("concurrency", it) }
        putJsonArray("cover") {
            cover.forEach { requirement ->
                add(buildJsonObject {
                    put("label", requirement.label)
                    put("minPercent", requirement.minPercent)
                })
            }
        }
    }
}

/** One trial of a model: Tear opens it, asks for choices, acts, checks, and closes it. */
internal interface TearTrial {
    /** Choices for the next step, as `ChoiceWire` objects (`{weight?, action}` or `{weight?, name, gen}`). */
    fun choices(): List<JsonObject>

    /** Runs one step: a single action, or every action of a concurrent round against one view. */
    fun act(actions: List<JsonElement>): List<JsonElement>

    /** Asserts invariants at quiet and returns the coverage labels reached since the last check. */
    fun check(): List<String>

    /** The model's observable state; must not change between acts. */
    fun snapshot(): JsonElement

    /** History entries recorded since the last call, as (name, data). */
    fun takeEvents(): List<Pair<String, JsonElement?>> = emptyList()

    /** Releases the trial's resources when Tear closes it. */
    fun close() {}
}

internal interface TearModel {
    val info: TestInfo

    fun open(seed: ULong, bug: String?): TearTrial
}

/** Generator descriptions in the JSON form Tear's `g.*` builders produce. */
internal object Gen {
    fun int(min: Long, max: Long): JsonObject = buildJsonObject {
        put("kind", "int")
        put("min", min)
        put("max", max)
    }

    fun constant(value: JsonElement): JsonObject = buildJsonObject {
        put("kind", "const")
        put("value", value)
    }

    fun constant(value: String): JsonObject = constant(JsonPrimitive(value))

    fun element(values: List<JsonElement>): JsonObject = buildJsonObject {
        put("kind", "element")
        put("values", JsonArray(values))
    }

    fun frequency(vararg of: Pair<Int, JsonObject>): JsonObject = buildJsonObject {
        put("kind", "frequency")
        putJsonArray("of") {
            of.forEach { (weight, gen) ->
                add(buildJsonObject {
                    put("weight", weight)
                    put("gen", gen)
                })
            }
        }
    }

    fun obj(vararg fields: Pair<String, JsonObject>): JsonObject = buildJsonObject {
        put("kind", "object")
        putJsonObject("fields") { fields.forEach { (key, gen) -> put(key, gen) } }
    }

    fun choice(name: String, gen: JsonObject, weight: Int = 1): JsonObject = buildJsonObject {
        put("weight", weight)
        put("name", name)
        put("gen", gen)
    }

    fun exact(action: JsonElement, weight: Int = 1): JsonObject = buildJsonObject {
        put("weight", weight)
        put("action", action)
    }
}

/** Reply envelope builder: `ok`, `result` or `error`, then the fixed fields, then the optional ones. */
internal object Replies {
    private val emptyDecisions = buildJsonObject {
        putJsonObject("platform") {
            putJsonArray("decisions") {}
            put("forced", 0)
        }
        putJsonObject("runtime") {
            putJsonArray("decisions") {}
            put("forced", 0)
        }
    }

    sealed interface Outcome {
        data object Plain : Outcome
        data class Result(val value: JsonElement) : Outcome
        data class Failed(val error: JsonObject) : Outcome
    }

    fun encode(
        id: Long,
        outcome: Outcome,
        node: String?,
        nowNs: ULong?,
        events: List<Pair<String, JsonElement?>> = emptyList(),
        state: JsonElement? = null,
        labels: List<String> = emptyList(),
    ): String = buildJsonObject {
        put("v", PROTOCOL_VERSION)
        put("id", id)
        when (outcome) {
            Outcome.Plain -> put("ok", true)
            is Outcome.Result -> {
                put("ok", true)
                put("result", outcome.value)
            }
            is Outcome.Failed -> {
                put("ok", false)
                put("error", outcome.error)
            }
        }
        put("idle", true)
        putJsonArray("out") {}
        put("nextTimerNs", JsonNull)
        putJsonObject("timers") { node?.let { put(it, JsonNull) } }
        putJsonArray("events") {
            events.forEach { (name, data) ->
                add(buildJsonObject {
                    put("node", node ?: "main")
                    put("name", name)
                    put("tNs", (nowNs ?: 0uL).toString())
                    data?.let { put("data", it) }
                })
            }
        }
        putJsonArray("done") {}
        put("decisions", emptyDecisions)
        putJsonArray("nodes") {}
        nowNs?.let { put("nowNs", it.toString()) }
        state?.let { put("state", it) }
        if (labels.isNotEmpty() && outcome !is Outcome.Failed) {
            putJsonArray("labels") { labels.distinct().forEach { tag -> add(buildJsonObject { put("tag", tag) }) } }
        }
    }.toString() + "\n"

    fun error(kind: String, message: String, stack: String? = null): JsonObject = buildJsonObject {
        put("kind", kind)
        put("message", message)
        stack?.let { put("stack", it) }
    }

    fun assertion(failure: TearAssertion): JsonObject = buildJsonObject {
        put("kind", "assert")
        put("message", "${failure.name}: ${failure.message}")
        putJsonObject("failure") {
            put("name", failure.name)
            put("message", failure.message)
            failure.expected?.let { put("expected", it) }
            failure.observed?.let { put("observed", it) }
        }
    }
}
