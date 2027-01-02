package gg.multiplex.core.offline

import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.io.InputStream
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response

/**
 * Brings a file into a partial one, going on after the bytes that are there already. A Plex server ends
 * every file it is sending to an account when it hears that something the account played has stopped, so
 * a break is nothing unusual.
 */
class FileTransfer(private val client: OkHttpClient) {
    sealed interface Outcome {
        /** Every byte the server announced is here. */
        data object Whole : Outcome

        /** The connection or the server failed. What has arrived stays, and asking again goes on from there. */
        data class Broken(val details: String) : Outcome

        /** The server will not send this file, now or later. */
        data class Refused(val code: Int) : Outcome

        /** The server can only send it from the start again, which the caller did not want. */
        data object OnlyFromTheStart : Outcome

        /** This device cannot store it. */
        data class Unwritable(val details: String) : Outcome
    }

    /**
     * Asks for what is missing in [part] of the file [known] from before, or for all of it. A file that
     * has changed meanwhile starts over, unless [startsOver] is off. [onSafe] says how many bytes are
     * sure to be there after the power goes: [part] itself can then be longer, with nothing in its end.
     */
    suspend fun fetch(
        url: String,
        part: File,
        known: RemoteFile?,
        startsOver: Boolean = true,
        onFile: suspend (RemoteFile) -> Unit = {},
        onBytes: (received: Long, total: Long?) -> Unit = { _, _ -> },
        onSafe: (bytes: Long) -> Unit = {},
    ): Outcome {
        val size = known?.size
        // Bytes of a file nothing is known about, or more of them than it has, are of no use.
        val from = part.length().takeIf { known != null && (size == null || it <= size) } ?: 0
        if (size != null && from == size) return Outcome.Whole
        val call = client.newCall(request(url, from, known))
        // A stalled server leaves a read blocked, where cancelling would wait for the network timeout.
        val hangUp = CoroutineScope(currentCoroutineContext()).launch(start = CoroutineStart.UNDISPATCHED) {
            try {
                awaitCancellation()
            } finally {
                call.cancel()
            }
        }
        try {
            call.execute().use { response ->
                return when {
                    response.code == HTTP_PARTIAL && from > 0 && known != null && response.goesOn(from, known) -> receive(response, part, from, known, onBytes, onSafe)
                    response.code == HTTP_PARTIAL || response.code == HTTP_RANGE -> startOver(url, part, startsOver, onFile, onBytes, onSafe)
                    response.isSuccessful && from > 0 && !startsOver -> Outcome.OnlyFromTheStart
                    response.isSuccessful -> response.file().let { file ->
                        onFile(file)
                        receive(response, part, 0, file, onBytes, onSafe)
                    }
                    response.code >= HTTP_SERVER_ERROR || response.code == HTTP_TIMEOUT || response.code == HTTP_BUSY -> Outcome.Broken("HTTP ${response.code}")
                    else -> Outcome.Refused(response.code)
                }
            }
        } catch (e: IOException) {
            currentCoroutineContext().ensureActive()
            return Outcome.Broken(e.message ?: e.javaClass.simpleName)
        } finally {
            hangUp.cancel()
        }
    }

    private suspend fun startOver(url: String, part: File, allowed: Boolean, onFile: suspend (RemoteFile) -> Unit, onBytes: (Long, Long?) -> Unit, onSafe: (Long) -> Unit): Outcome {
        if (!allowed) return Outcome.OnlyFromTheStart
        if (part.exists() && !part.delete()) return Outcome.Unwritable("could not replace ${part.name}")
        return fetch(url, part, null, startsOver = false, onFile, onBytes, onSafe)
    }

    private fun request(url: String, from: Long, known: RemoteFile?): Request = Request.Builder().url(url).apply {
        // Compressed, a length would say nothing about the file.
        header("Accept-Encoding", "identity")
        if (from > 0) {
            header("Range", "bytes=$from-")
            known?.validator?.let { header("If-Range", it) }
        }
    }.build()

    private suspend fun receive(response: Response, part: File, from: Long, file: RemoteFile, onBytes: (Long, Long?) -> Unit, onSafe: (Long) -> Unit): Outcome {
        val output = try {
            FileOutputStream(part, from > 0)
        } catch (e: IOException) {
            return Outcome.Unwritable(e.message ?: "could not open ${part.name}")
        }
        output.use {
            onBytes(from, file.size)
            val settle = {
                output.fd.sync()
                onSafe(part.length())
            }
            val received = try {
                copy(response.body.byteStream(), output, from, settle) { onBytes(it, file.size) }
            } catch (e: IOException) {
                settle()
                throw e
            }
            if (received is Copied.Unwritable) return Outcome.Unwritable(received.details)
            val bytes = (received as? Copied.Here)?.bytes ?: 0
            try {
                settle()
            } catch (e: IOException) {
                return Outcome.Unwritable(e.message ?: "could not save ${part.name}")
            }
            onBytes(bytes, file.size)
            return if (file.size == null || bytes == file.size) Outcome.Whole else Outcome.Broken("received $bytes of ${file.size} bytes")
        }
    }

    private sealed interface Copied {
        data class Here(val bytes: Long) : Copied

        data class Unwritable(val details: String) : Copied
    }

    private suspend fun copy(input: InputStream, output: FileOutputStream, from: Long, settle: () -> Unit, onStep: (Long) -> Unit): Copied {
        val buffer = ByteArray(BUFFER_BYTES)
        var received = from
        var reported = from
        var settled = from
        while (true) {
            currentCoroutineContext().ensureActive()
            val read = input.read(buffer)
            if (read < 0) return Copied.Here(received)
            try {
                output.write(buffer, 0, read)
                received += read
                if (received - settled >= SETTLE_BYTES) {
                    settled = received
                    settle()
                }
            } catch (e: IOException) {
                return Copied.Unwritable(e.message ?: "could not write")
            }
            if (received - reported >= STEP_BYTES) {
                reported = received
                onStep(received)
            }
        }
    }

    private fun Response.file() = RemoteFile(body.contentLength().takeIf { it >= 0 }, header("ETag"), header("Last-Modified"))

    /**
     * Whether this is the rest of [known] from [from] on. Plex ignores `If-Range` and sends the rest of
     * whatever file is there now, so only this tells. One that gives neither ETag nor date is held to the size.
     */
    private fun Response.goesOn(from: Long, known: RemoteFile): Boolean {
        val (start, total) = CONTENT_RANGE.matchEntire(header("Content-Range").orEmpty())?.destructured ?: return false
        val date = header("Last-Modified")
        // Next to an ETag, an answer to `If-Range` may leave the date out.
        val same = (known.etag == null || header("ETag") == known.etag) &&
            (known.modified == null || date == known.modified || date == null && known.etag != null)
        return start.toLongOrNull() == from && same && (known.size == null || total == "*" || total.toLongOrNull() == known.size)
    }

    private companion object {
        val CONTENT_RANGE = Regex("""bytes (\d+)-\d+/(\d+|\*)""")
        const val HTTP_PARTIAL = 206
        const val HTTP_TIMEOUT = 408
        const val HTTP_RANGE = 416
        const val HTTP_BUSY = 429
        const val HTTP_SERVER_ERROR = 500
        const val BUFFER_BYTES = 64 * 1024
        const val STEP_BYTES = 512 * 1024L

        /** What has to come again at most after the power went. */
        const val SETTLE_BYTES = 16 * 1024 * 1024L
    }
}
