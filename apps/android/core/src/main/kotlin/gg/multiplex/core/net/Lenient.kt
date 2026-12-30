package gg.multiplex.core.net

import kotlinx.serialization.DeserializationStrategy
import kotlinx.serialization.ExperimentalSerializationApi
import kotlinx.serialization.KSerializer
import kotlinx.serialization.SealedSerializationApi
import kotlinx.serialization.SerialInfo
import kotlinx.serialization.descriptors.PrimitiveKind
import kotlinx.serialization.descriptors.SerialDescriptor
import kotlinx.serialization.descriptors.StructureKind
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.JsonTransformingSerializer

/**
 * What an answer is about: it can be left out, but anything there that is no list makes the answer an
 * error, so that it never looks like an empty list. With [needsOne], entries that are all odd do too.
 */
@OptIn(ExperimentalSerializationApi::class)
@SerialInfo
@Target(AnnotationTarget.PROPERTY)
internal annotation class Listing(val needsOne: Boolean = false)

/** A serializer that brings a value into its usual [shape] first, for parts Plex sends in more than one. */
@OptIn(ExperimentalSerializationApi::class)
internal abstract class Reshaping<T : Any>(serializer: KSerializer<T>) : JsonTransformingSerializer<T>(serializer) {
    abstract fun shape(element: JsonElement): JsonElement
    final override fun transformDeserialize(element: JsonElement): JsonElement = shape(element)

    override val descriptor: SerialDescriptor = ReshapedDescriptor(serializer.descriptor, ::shape)
}

@OptIn(ExperimentalSerializationApi::class, SealedSerializationApi::class)
private class ReshapedDescriptor(original: SerialDescriptor, val shape: (JsonElement) -> JsonElement) : SerialDescriptor by original

/**
 * Reads what Plex sends when a part of it is odd. A detail that makes no sense is dropped, or else the
 * smallest thing around it that can go: a cast member without a name, not the film. A row that lacks what
 * it cannot do without, such as a title's name, is left out of its list. In a list of nullable rows it
 * leaves a null, so that the places of the others do not shift.
 */
@OptIn(ExperimentalSerializationApi::class)
internal object Lenient {
    /** The plain way first, so that only what is odd takes longer. Throws as [PlexJson] does when nothing can be made of [text]. */
    fun <T> decode(decoder: DeserializationStrategy<T>, text: String): T = try {
        PlexJson.decodeFromString(decoder, text)
    } catch (odd: IllegalArgumentException) {
        // A SerializationException is one of these too.
        val fitting = try {
            fit(decoder.descriptor, PlexJson.parseToJsonElement(text))
        } catch (_: NoListing) {
            null
        }
        PlexJson.decodeFromJsonElement(decoder, fitting ?: throw odd)
    }

    /** What is there instead of a [Listing] costs the whole answer. */
    private class NoListing : IllegalArgumentException()

    /** [sent] without what does not fit [wanted], or null when nothing of it does. */
    private fun fit(wanted: SerialDescriptor, sent: JsonElement): JsonElement? {
        if (sent is JsonNull) return sent.takeIf { wanted.isNullable }
        if (wanted is ReshapedDescriptor) return fitShape(wanted, wanted.shape(sent))
        return fitShape(wanted, sent)
    }

    private fun fitShape(wanted: SerialDescriptor, sent: JsonElement): JsonElement? = when (wanted.kind) {
        StructureKind.CLASS, StructureKind.OBJECT -> (sent as? JsonObject)?.let { fitFields(wanted, it) }
        StructureKind.LIST -> (sent as? JsonArray)?.let { rows ->
            val row = wanted.getElementDescriptor(0)
            JsonArray(rows.mapNotNull { sent -> sent.takeUnless { isStrange(row, it) }?.let { fit(row, it) } ?: JsonNull.takeIf { row.isNullable } })
        }
        is PrimitiveKind -> sent.takeIf { it is JsonPrimitive && accepts(wanted, it) }
        // Read as it comes, such as a JSON object.
        else -> sent
    }

    /** Whether [sent] has nothing that a row can hold, which would pass for an empty one where every detail is optional. */
    private fun isStrange(row: SerialDescriptor, sent: JsonElement): Boolean =
        row.kind == StructureKind.CLASS && sent is JsonObject && (0 until row.elementsCount).none { row.getElementName(it) in sent }

    private fun fitFields(wanted: SerialDescriptor, sent: JsonObject): JsonObject? {
        val fields = sent.toMutableMap()
        for (index in 0 until wanted.elementsCount) {
            val name = wanted.getElementName(index)
            val value = sent[name]
            val fitting = value?.let { fit(wanted.getElementDescriptor(index), it) }
            val listing = wanted.getElementAnnotations(index).firstNotNullOfOrNull { it as? Listing }
            if (listing != null && value != null) {
                val rows = fitting as? JsonArray ?: throw NoListing()
                if (listing.needsOne && rows.isEmpty() && value is JsonArray && value.isNotEmpty()) throw NoListing()
            }
            when {
                fitting != null -> fields[name] = fitting
                wanted.isElementOptional(index) || wanted.getElementDescriptor(index).isNullable -> fields.remove(name)
                else -> return null
            }
        }
        return JsonObject(fields)
    }

    private val INTEGER = Regex("""-?\d+""")
    private val NUMBER = Regex("""-?\d+(\.\d+)?([eE][+-]?\d+)?""")

    private fun accepts(wanted: SerialDescriptor, sent: JsonPrimitive): Boolean {
        val text = sent.content
        LenientSpellings[wanted.serialName.removeSuffix("?")]?.let { accepts -> return accepts(sent) }
        return when (wanted.kind) {
            PrimitiveKind.STRING -> sent.isString
            PrimitiveKind.BOOLEAN -> text == "true" || text == "false"
            PrimitiveKind.INT -> INTEGER.matches(text) && text.toIntOrNull() != null
            PrimitiveKind.LONG -> INTEGER.matches(text) && text.toLongOrNull() != null
            PrimitiveKind.DOUBLE -> NUMBER.matches(text) && text.toDouble().isFinite()
            // No answer has another kind so far. A new one is read as strictly as before.
            else -> true
        }
    }
}
