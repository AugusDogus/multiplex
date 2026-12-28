package gg.multiplex.android.downloads

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexJson
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.offline.DownloadKey
import gg.multiplex.core.offline.DownloadRecord
import gg.multiplex.core.offline.OfflineConversions
import gg.multiplex.core.offline.OfflineScope
import gg.multiplex.core.playback.DecoderSupport
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.cancelAndJoin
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
import java.security.MessageDigest

/** Lifecycle of one offline copy, keyed by [DownloadKey] in [DownloadManager.states]. */
sealed interface DownloadState {
    /** The server is repackaging the file into one this device plays. */
    data class Preparing(val fraction: Float) : DownloadState

    data class Running(val receivedBytes: Long, val totalBytes: Long?) : DownloadState {
        /** 0..1 when the server sent a length; null renders an indeterminate indicator. */
        val fraction: Float? get() = totalBytes?.takeIf { it > 0 }?.let { (receivedBytes.toFloat() / it).coerceIn(0f, 1f) }
    }

    data class Done(val record: DownloadRecord, val file: File) : DownloadState {
        val item: MediaItem get() = record.item

        /** `file://` URI the player opens without any network. */
        val uri: String get() = "file://${file.absolutePath}"
        val container: String get() = file.extension
    }

    data class Failed(val error: PlexError.Download) : DownloadState
}

/**
 * Downloads original media files (or copies the server converts first) for offline playback, scoped by Plex Home profile and server:
 * `root/<profile>/<server>/<ratingKey>.<container>`. A copy is complete exactly when its
 * `<ratingKey>.json` [DownloadRecord] sits next to the media file; bytes stream into a `.part`
 * file first, so an interrupted download never looks done.
 */
class DownloadManager(
    private val root: File,
    private val client: OkHttpClient,
    private val scope: CoroutineScope,
    private val io: CoroutineDispatcher = Dispatchers.IO,
) {
    private val _states = MutableStateFlow<Map<DownloadKey, DownloadState>>(emptyMap())
    val states: StateFlow<Map<DownloadKey, DownloadState>> = _states.asStateFlow()
    private val jobs = mutableMapOf<DownloadKey, Job>()

    /**
     * Finds completed downloads from earlier sessions. Copies from before profile scoping cannot
     * be attributed to a profile and stay hidden. A partial file whose download died with the app
     * cannot be resumed, and may hold gigabytes, so it goes.
     */
    fun restore(): Job = scope.launch(io) {
        val files = root.walkTopDown().maxDepth(SCOPED_DEPTH).filter { it.isFile }.toList()
        files.filter { it.extension == PART && !isDownloading(it) }.forEach(File::delete)
        val found = files.filter { it.extension == METADATA }.mapNotNull { meta ->
            val record = try {
                PlexJson.decodeFromString(DownloadRecord.serializer(), meta.readText())
            } catch (_: SerializationException) {
                return@mapNotNull null
            } catch (_: IllegalArgumentException) {
                return@mapNotNull null
            } catch (_: IOException) {
                return@mapNotNull null
            }
            if (record.key.ratingKey != record.item.ratingKey) return@mapNotNull null
            val media = mediaFile(record.key, record.item)
            // A record only counts where its own key says it lives, so a moved file never changes owner.
            if (media.isFile && metadataFile(record.key) == meta) record.key to DownloadState.Done(record, media) else null
        }
        _states.update { current -> found.toMap() + current }
    }

    /** Whether [part] belongs to a download of this session; its state is there before its file. */
    private fun isDownloading(part: File): Boolean = _states.value.any { (key, state) ->
        (state is DownloadState.Preparing || state is DownloadState.Running) &&
            part.parentFile == scopeDir(key.scope) && part.name.startsWith("${stem(key.ratingKey)}.")
    }

    /** The completed offline copy for [key], if there is one. */
    fun local(key: DownloadKey): DownloadState.Done? = _states.value[key] as? DownloadState.Done

    /** Starts downloading [item] from the authenticated [url]; a running or finished copy is kept. */
    fun start(key: DownloadKey, serverName: String, item: MediaItem, url: String) =
        run(key, item) { fetch(DownloadRecord(key, serverName, item), url) }

    /** Has the server repackage [item] first, then downloads that copy and drops it from the server. */
    fun startConverted(key: DownloadKey, server: VerifiedServer, item: MediaItem, conversions: OfflineConversions, decoders: DecoderSupport) = run(key, item) {
        _states.update { it + (key to DownloadState.Preparing(0f)) }
        val copy = when (val started = conversions.start(server, item, decoders)) {
            is PlexResult.Err -> return@run failed(item, started.error)
            is PlexResult.Ok -> started.value
        }
        try {
            val url = conversions.await(server, copy) { progress -> _states.update { it + (key to DownloadState.Preparing(progress)) } }
                .flatMap { conversions.fileUrl(server, copy) }
            when (url) {
                is PlexResult.Err -> failed(item, url.error)
                is PlexResult.Ok -> fetch(DownloadRecord(key, server.name, copy.item), url.value)
            }
        } catch (e: CancellationException) {
            partFile(key, copy.item).delete()
            throw e
        } finally {
            // Outlives a cancelled download, so the server never keeps converting for nobody. The copy
            // expires on the server by itself if this fails.
            scope.launch(io) { conversions.discard(server, copy) }
        }
    }

    private fun failed(item: MediaItem, error: PlexError): DownloadState =
        DownloadState.Failed(error as? PlexError.Download ?: PlexError.Download(item.ratingKey, "${item.title} was not downloaded. ${error.message}", error.details))

    private fun run(key: DownloadKey, item: MediaItem, download: suspend () -> DownloadState) {
        if (key.ratingKey != item.ratingKey || key.profileUuid.isBlank() || key.serverMachineId.isBlank()) {
            val error = PlexError.Download(key.ratingKey, "\"${item.title}\" was not downloaded, because Multiplex could not tell which profile it is for. Open it from your server, then try again.")
            _states.update { it + (key to DownloadState.Failed(error)) }
            return
        }
        val existing = _states.value[key]
        if (existing is DownloadState.Preparing || existing is DownloadState.Running || existing is DownloadState.Done) return
        _states.update { it + (key to DownloadState.Running(0, null)) }
        jobs[key] = scope.launch(io) {
            val outcome = try {
                download()
            } catch (e: CancellationException) {
                partFile(key, item).delete()
                throw e
            }
            _states.update { it + (key to outcome) }
        }
    }

    /** Cancels a running download and removes any offline copy for [key]. */
    suspend fun delete(key: DownloadKey) {
        jobs.remove(key)?.cancelAndJoin()
        _states.update { it - key }
        withContext(io) {
            val stem = stem(key.ratingKey)
            scopeDir(key.scope).listFiles { file -> file.name.startsWith("$stem.") }.orEmpty().forEach(File::delete)
        }
    }

    private suspend fun fetch(record: DownloadRecord, url: String): DownloadState {
        val (key, _, item) = record
        fun failed(why: String, details: String? = null) = DownloadState.Failed(
            PlexError.Download(item.ratingKey, "\"${item.title}\" was not downloaded: $why Nothing was kept on this device.", details),
        )
        val unwritable = "this device could not save it. Free up some space, then try again."
        val dir = scopeDir(key.scope)
        if (!dir.isDirectory && !dir.mkdirs()) return failed(unwritable)
        val part = partFile(key, item)
        val call = client.newCall(Request.Builder().url(url).build())
        // A stalled server leaves the read below blocked, where cancelling the download would wait for the network timeout.
        val hangUp = CoroutineScope(currentCoroutineContext()).launch(start = CoroutineStart.UNDISPATCHED) {
            try {
                awaitCancellation()
            } finally {
                call.cancel()
            }
        }
        try {
            call.execute().use { response ->
                if (!response.isSuccessful) return failed("your Plex server would not send it. Try again in a moment.", "HTTP ${response.code}")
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
                                _states.update { it + (key to DownloadState.Running(received, total)) }
                            }
                        }
                    }
                }
                if (total != null && received != total) {
                    part.delete()
                    return failed("the connection ended early. Try again when it is stable.", "received $received of $total bytes")
                }
            }
            val media = mediaFile(key, item)
            if (!part.renameTo(media)) {
                part.delete()
                return failed(unwritable)
            }
            metadataFile(key).writeText(PlexJson.encodeToString(DownloadRecord.serializer(), record))
            return DownloadState.Done(record, media)
        } catch (e: IOException) {
            part.delete()
            currentCoroutineContext().ensureActive()
            return failed("the connection was lost, or this device has no space left. Check both, then try again.", e.message ?: e.javaClass.simpleName)
        } finally {
            hangUp.cancel()
        }
    }

    private fun scopeDir(scope: OfflineScope): File = File(File(root, stem(scope.profileUuid)), stem(scope.serverMachineId))

    private fun extension(item: MediaItem): String {
        val raw = item.firstPart?.container ?: item.media.firstOrNull()?.container
        return raw?.lowercase()?.filter(Char::isLetterOrDigit)?.takeIf { it.isNotEmpty() && it != METADATA } ?: "bin"
    }

    private fun mediaFile(key: DownloadKey, item: MediaItem): File = File(scopeDir(key.scope), "${stem(key.ratingKey)}.${extension(item)}")

    private fun partFile(key: DownloadKey, item: MediaItem): File = File(scopeDir(key.scope), "${stem(key.ratingKey)}.${extension(item)}.$PART")

    private fun metadataFile(key: DownloadKey): File = File(scopeDir(key.scope), "${stem(key.ratingKey)}.$METADATA")

    companion object {
        private const val METADATA = "json"
        private const val PART = "part"
        private const val BUFFER_BYTES = 64 * 1024
        private const val PROGRESS_STEP_BYTES = 512 * 1024L
        private const val MAX_STEM = 64

        /** `root/<profile>/<server>/<file>`: records sit exactly three levels below the root. */
        private const val SCOPED_DEPTH = 3

        /**
         * A file-name-safe, injective stem: ids made only of `[A-Za-z0-9_-]` are used as-is, anything
         * else is hashed behind a `~` (which plain ids never contain), so two ids never share files.
         * Stems never contain `.`, so `<stem>.` prefixes only ever match one item's files.
         */
        fun stem(id: String): String {
            val plain = id.isNotEmpty() && id.length <= MAX_STEM && id.all { it.isLetterOrDigit() && it.code < ASCII_LIMIT || it == '-' || it == '_' }
            if (plain) return id
            val digest = MessageDigest.getInstance("SHA-256").digest(id.toByteArray(Charsets.UTF_8))
            return "~" + digest.joinToString("") { "%02x".format(it) }.take(MAX_STEM / 2)
        }

        private const val ASCII_LIMIT = 128

        /** Copies of [scope] keyed by rating key, which is unique inside one profile on one server. */
        fun scoped(states: Map<DownloadKey, DownloadState>, scope: OfflineScope): Map<String, DownloadState> =
            states.filterKeys { it.scope == scope }.mapKeys { it.key.ratingKey }

        /** Every completed copy that belongs to [profileUuid], across all of its servers. */
        fun completed(states: Map<DownloadKey, DownloadState>, profileUuid: String): List<DownloadState.Done> =
            states.filterKeys { it.profileUuid == profileUuid }.values.filterIsInstance<DownloadState.Done>()
                .sortedWith(compareBy({ it.record.serverName.lowercase() }, { (it.item.grandparentTitle ?: it.item.title).lowercase() }, { it.item.parentIndex ?: 0 }, { it.item.index ?: 0 }))
    }
}
