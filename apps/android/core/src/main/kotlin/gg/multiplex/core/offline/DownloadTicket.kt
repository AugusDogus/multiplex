package gg.multiplex.core.offline

import gg.multiplex.core.media.MediaItem
import kotlinx.serialization.Serializable

/** What a server says of a file, to tell later whether it is still the same one. */
@Serializable
data class RemoteFile(val size: Long? = null, val etag: String? = null, val modified: String? = null) {
    /** What `If-Range` takes. A weak ETag does not promise the same bytes. */
    val validator: String? get() = etag?.takeUnless { it.startsWith("W/") } ?: modified
}

/** Where a conversion is in the server's download queue. */
@Serializable
data class ConversionPlace(val queue: Long, val id: Long)

/** Why a download stopped for good, until the viewer tries again. */
@Serializable
data class DownloadFailure(val message: String, val details: String? = null)

/**
 * A download that is not finished, as kept on this device. It holds no address and no token: both are
 * looked up from the saved sign-in whenever it runs.
 */
@Serializable
data class DownloadTicket(
    val record: DownloadRecord,
    val addedAtMs: Long,
    /** Whether the server has to convert the file first. */
    val converts: Boolean = false,
    val conversion: ConversionPlace? = null,
    /** The file that has begun to arrive. */
    val file: RemoteFile? = null,
    val failure: DownloadFailure? = null,
    /** What to convert, while [record] names what is made of it. */
    val original: MediaItem? = null,
    /** How often it was converted anew since the viewer asked for it. */
    val restarts: Int = 0,
    /** How many bytes of [file] are on this device for sure, whatever the partial file looks like. Null in tickets from before this was kept. */
    val safeBytes: Long? = null,
) {
    val key: DownloadKey get() = record.key

    /** Without anything of its conversion, which the server no longer has or cannot send the rest of. */
    fun convertedAnew(): DownloadTicket = copy(record = record.copy(item = original ?: record.item), conversion = null, file = null, restarts = restarts + 1)
}
