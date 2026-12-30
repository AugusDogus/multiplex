package gg.multiplex.core.net

import kotlinx.serialization.KSerializer
import kotlinx.serialization.SerializationException
import kotlinx.serialization.descriptors.PrimitiveKind
import kotlinx.serialization.descriptors.PrimitiveSerialDescriptor
import kotlinx.serialization.descriptors.SerialDescriptor
import kotlinx.serialization.encoding.Decoder
import kotlinx.serialization.encoding.Encoder
import kotlinx.serialization.json.JsonDecoder
import kotlinx.serialization.json.JsonPrimitive

/** Which spellings each serializer here accepts, by the name of its descriptor. */
internal val LenientSpellings: Map<String, (JsonPrimitive) -> Boolean> = mapOf(
    LenientInt.descriptor.serialName to { it.content.toIntOrNull() != null },
    LenientLong.descriptor.serialName to { it.content.toLongOrNull() != null },
    LenientBoolean.descriptor.serialName to { LenientBoolean.parse(it) != null },
)

/**
 * Real Plex servers send some numeric and flag fields as strings (`"childCount":"3"`) or as `0`/`1`.
 * These serializers accept exactly those spellings and still reject anything else (`"three"`,
 * `"yes"`, `2.5`, `null` where a value is required), so a field only gets the leniency Plex actually needs.
 * What they reject is odd, and [Lenient] drops it.
 */
private fun Decoder.primitive(kind: String): JsonPrimitive {
    val json = this as? JsonDecoder ?: throw SerializationException("$kind fields can only be decoded from JSON")
    val element = json.decodeJsonElement()
    return element as? JsonPrimitive ?: throw SerializationException("Expected $kind, got $element")
}

/** An integer sent as `3` or `"3"`. */
internal object LenientInt : KSerializer<Int> {
    override val descriptor: SerialDescriptor = PrimitiveSerialDescriptor("gg.multiplex.core.net.LenientInt", PrimitiveKind.INT)

    override fun deserialize(decoder: Decoder): Int {
        val primitive = decoder.primitive("an integer")
        return primitive.content.toIntOrNull() ?: throw SerializationException("Expected an integer, got $primitive")
    }

    override fun serialize(encoder: Encoder, value: Int) = encoder.encodeInt(value)
}

/** A long integer sent as `81` or `"81"`. */
internal object LenientLong : KSerializer<Long> {
    override val descriptor: SerialDescriptor = PrimitiveSerialDescriptor("gg.multiplex.core.net.LenientLong", PrimitiveKind.LONG)

    override fun deserialize(decoder: Decoder): Long {
        val primitive = decoder.primitive("an integer")
        return primitive.content.toLongOrNull() ?: throw SerializationException("Expected an integer, got $primitive")
    }

    override fun serialize(encoder: Encoder, value: Long) = encoder.encodeLong(value)
}

/** A flag sent as `true`/`false`, `1`/`0` or `"1"`/`"0"`. */
internal object LenientBoolean : KSerializer<Boolean> {
    override val descriptor: SerialDescriptor = PrimitiveSerialDescriptor("gg.multiplex.core.net.LenientBoolean", PrimitiveKind.BOOLEAN)

    override fun deserialize(decoder: Decoder): Boolean {
        val primitive = decoder.primitive("a boolean")
        return parse(primitive) ?: throw SerializationException("Expected a boolean or 0/1, got $primitive")
    }

    fun parse(primitive: JsonPrimitive): Boolean? = (if (primitive.isString) STRING_FLAGS else BARE_FLAGS)[primitive.content]

    override fun serialize(encoder: Encoder, value: Boolean) = encoder.encodeBoolean(value)

    private val STRING_FLAGS = mapOf("1" to true, "0" to false)
    private val BARE_FLAGS = STRING_FLAGS + mapOf("true" to true, "false" to false)
}
