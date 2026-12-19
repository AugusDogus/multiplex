package gg.multiplex.android.downloads

import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexJson
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.serialization.SerializationException
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import okhttp3.OkHttpClient
import okhttp3.Request
import java.io.File
import java.io.IOException

/** Lifecycle of one offline copy, keyed by rating key in [DownloadManager.states]. */
sealed interface DownloadState {
    data class Running(val receivedBytes: Long, val totalBytes: Long?) : DownloadState {
        /** 0..1 when the server sent a length; null renders an indeterminate indicator. */
        val fraction: Float? get() = totalBytes?.takeIf { it > 0 }?.let { (receivedBytes.toFloat() / it).coerceIn(0f, 1f) }
    }

    data class Done(val item: MediaItem, val file: File) : DownloadState {
        /** `file://` URI the player opens without any network. */
        val uri: String get() = "file://${file.absolutePath}"
        val container: String get() = file.extension
    }

    data class Failed(val error: PlexError.Download) : DownloadState
}

/**
 * Downloads original media files into [root] (`filesDir/downloads/`) for offline playback.
 * A copy is complete exactly when its `<key>.json` metadata sits next to `<key>.<container>`;
 * bytes stream into `<key>.<container>.part` first, so an interrupted download never looks done.
 */
class DownloadManager(
    private val root: File,
    private val client: OkHttpClient,
    private val scope: CoroutineScope,
    private val io: CoroutineDispatcher = Dispatchers.IO,
) {
    private val _states = MutableStateFlow<Map<String, DownloadState>>(emptyMap())
    val states: StateFlow<Map<String, DownloadState>> = _states.asStateFlow()
    private val jobs = mutableMapOf<String, Job>()

    /** Finds completed downloads from earlier sessions. */
    fun restore(): Job = scope.launch(io) {
        val found = root.listFiles { file -> file.extension == METADATA }.orEmpty().mapNotNull { meta ->
            val item = try {
                PlexJson.decodeFromString(MediaItem.serializer(), meta.readText())
            } catch (_: SerializationException) {
                return@mapNotNull null
            } catch (_: IOException) {
                return@mapNotNull null
            }
            val media = mediaFile(item)
            if (media.isFile) item.ratingKey to DownloadState.Done(item, media) else null
        }
        _states.update { current -> found.toMap() + current }
    }

    /** The completed offline copy of [ratingKey], if there is one. */
    fun local(ratingKey: String): DownloadState.Done? = _states.value[ratingKey] as? DownloadState.Done

    /** Starts downloading [item] from the authenticated [url]; a running or finished copy is kept. */
    fun start(item: MediaItem, url: String) {
        val key = item.ratingKey
        val existing = _states.value[key]
        if (existing is DownloadState.Running || existing is DownloadState.Done) return
        _states.update { it + (key to DownloadState.Running(0, null)) }
        jobs[key] = scope.launch(io) {
            val outcome = try {
                fetch(item, url)
            } catch (e: CancellationException) {
                partFile(item).delete()
                throw e
            }
            _states.update { it + (key to outcome) }
        }
    }

    /** Cancels a running download and removes any offline copy of [ratingKey]. */
    suspend fun delete(ratingKey: String) {
        jobs.remove(ratingKey)?.cancel()
        _states.update { it - ratingKey }
        withContext(io) {
            val stem = stem(ratingKey)
            root.listFiles { file -> file.name.startsWith("$stem.") }.orEmpty().forEach(File::delete)
        }
    }

    private suspend fun fetch(item: MediaItem, url: String): DownloadState {
        val host = url.toHttpUrlOrNull()?.host ?: "the server"
        fun failed(why: String) = DownloadState.Failed(
            PlexError.Download(item.ratingKey, "Could not download \"${item.title}\" from $host ($why). Nothing was kept on this device; retry when the connection is stable."),
        )
        if (!root.isDirectory && !root.mkdirs()) return failed("storage is not writable")
        val part = partFile(item)
        val call = client.newCall(Request.Builder().url(url).build())
        val job = currentCoroutineContext()[Job]
        val cancelHook = job?.invokeOnCompletion { call.cancel() }
        try {
            call.execute().use { response ->
                if (!response.isSuccessful) return failed("HTTP ${response.code}")
                val body = response.body
                val total = body.contentLength().takeIf { it > 0 }
                var received = 0L
                var reported = 0L
                body.byteStream().use { input ->
                    part.outputStream().use { output ->
                        val buffer = ByteArray(BUFFER_BYTES)
                        while (true) {
                            currentCoroutineContext().ensureActive()
                            val read = input.read(buffer)
                            if (read < 0) break
                            output.write(buffer, 0, read)
                            received += read
                            if (received - reported >= PROGRESS_STEP_BYTES) {
                                reported = received
                                _states.update { it + (item.ratingKey to DownloadState.Running(received, total)) }
                            }
                        }
                    }
                }
                if (total != null && received != total) {
                    part.delete()
                    return failed("received $received of $total bytes")
                }
            }
            val media = mediaFile(item)
            if (!part.renameTo(media)) {
                part.delete()
                return failed("storage is not writable")
            }
            metadataFile(item.ratingKey).writeText(PlexJson.encodeToString(MediaItem.serializer(), item))
            return DownloadState.Done(item, media)
        } catch (e: IOException) {
            part.delete()
            return failed(e.message ?: e.javaClass.simpleName)
        } finally {
            cancelHook?.dispose()
        }
    }

    /** Stems never contain `.`, so `<stem>.` prefixes only ever match one item's files. */
    private fun stem(ratingKey: String): String = ratingKey.filter { it.isLetterOrDigit() || it == '-' || it == '_' }.ifEmpty { "item" }

    private fun extension(item: MediaItem): String {
        val raw = item.firstPart?.container ?: item.media.firstOrNull()?.container
        return raw?.lowercase()?.filter(Char::isLetterOrDigit)?.takeIf { it.isNotEmpty() && it != METADATA } ?: "bin"
    }

    private fun mediaFile(item: MediaItem): File = File(root, "${stem(item.ratingKey)}.${extension(item)}")

    private fun partFile(item: MediaItem): File = File(root, "${stem(item.ratingKey)}.${extension(item)}.part")

    private fun metadataFile(ratingKey: String): File = File(root, "${stem(ratingKey)}.$METADATA")

    private companion object {
        const val METADATA = "json"
        const val BUFFER_BYTES = 64 * 1024
        const val PROGRESS_STEP_BYTES = 512 * 1024L
    }
}
