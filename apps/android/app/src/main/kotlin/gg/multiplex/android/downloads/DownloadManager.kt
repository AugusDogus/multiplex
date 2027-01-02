package gg.multiplex.android.downloads

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexJson
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.offline.DownloadFailure
import gg.multiplex.core.offline.DownloadKey
import gg.multiplex.core.offline.DownloadRecord
import gg.multiplex.core.offline.DownloadTicket
import gg.multiplex.core.offline.FileTransfer
import gg.multiplex.core.offline.OfflineConversion
import gg.multiplex.core.offline.OfflineConversions
import gg.multiplex.core.offline.OfflineScope
import gg.multiplex.core.offline.renameDurably
import gg.multiplex.core.offline.replaceDurably
import gg.multiplex.core.playback.DecoderSupport
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile
import java.security.MessageDigest
import java.util.concurrent.ConcurrentHashMap
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import kotlinx.serialization.KSerializer
import okhttp3.OkHttpClient

/** Lifecycle of one offline copy, keyed by [DownloadKey] in [DownloadManager.states]. */
sealed interface DownloadState {
    /** Not running at the moment. It goes on by itself. */
    data class Waiting(val why: Why, val receivedBytes: Long = 0, val totalBytes: Long? = null) : DownloadState {
        enum class Why { Turn, Network, Server }

        val fraction: Float? get() = part(receivedBytes, totalBytes)
    }

    /** The server is repackaging the file into one this device plays. */
    data class Preparing(val fraction: Float) : DownloadState

    data class Running(val receivedBytes: Long, val totalBytes: Long?) : DownloadState {
        /** 0..1 when the server sent a length; null renders an indeterminate indicator. */
        val fraction: Float? get() = part(receivedBytes, totalBytes)
    }

    data class Done(val record: DownloadRecord, val file: File) : DownloadState {
        val item: MediaItem get() = record.item

        /** `file://` URI the player opens without any network. */
        val uri: String get() = "file://${file.absolutePath}"
        val container: String get() = file.extension
    }

    /** Stopped until the viewer tries again, which goes on after the [keptBytes]. */
    data class Failed(val error: PlexError.Download, val keptBytes: Long = 0) : DownloadState

    /** How far along it is; null when it stopped, or before that is known. */
    val progress: Float?
        get() = when (this) {
            is Waiting -> fraction
            is Preparing -> fraction
            is Running -> fraction
            is Done, is Failed -> null
        }

    /** Whether trying again can help: it failed, or it waits for a server that may be back. */
    val canRetry: Boolean get() = this is Failed || this is Waiting && why == Waiting.Why.Server

    private companion object {
        fun part(received: Long, total: Long?): Float? = total?.takeIf { it > 0 }?.let { (received.toFloat() / it).coerceIn(0f, 1f) }
    }
}

/** Who is signed in, and where their servers are right now. No download keeps an address or a token. */
interface DownloadAccount {
    /** Null while nobody is signed in. */
    val profileUuid: String?

    suspend fun server(machineIdentifier: String): PlexResult<VerifiedServer>

    /** The server did not answer where it was, so it is looked for again. */
    fun forgetServers()
}

/** How much of a show, a season or an album is on this device: how many are [done], [open] and, of those, [failed]. */
data class PartsKept(val done: Int = 0, val open: Int = 0, val failed: Int = 0)

/** How the downloads are doing as a whole, for whatever keeps the app alive meanwhile. */
enum class Outlook { Idle, Working, Stuck }

/**
 * Downloads original media files (or copies the server converts first) for offline playback, scoped by Plex Home profile and server:
 * `root/<profile>/<server>/<ratingKey>.<container>`. A copy is complete exactly when its
 * `<ratingKey>.json` [DownloadRecord] sits next to the media file; bytes stream into a `.part`
 * file first, so an interrupted download never looks done.
 *
 * An unfinished one has a `<ratingKey>.ticket` with its [DownloadTicket] beside the partial file, so it
 * goes on from the same byte after a break, and after the app or the device was off. The ticket goes only
 * once the record and the media are on disk for good, so a power cut leaves one or the other. One runs at a
 * time, in the order they were asked for. This class does the work wherever the app happens to run;
 * `DownloadHost` gives the system a reason to let it.
 */
class DownloadManager(
    private val root: File,
    client: OkHttpClient,
    private val scope: CoroutineScope,
    private val account: DownloadAccount,
    private val online: StateFlow<Boolean>,
    private val conversions: OfflineConversions,
    private val decoders: DecoderSupport,
    private val io: CoroutineDispatcher = Dispatchers.IO,
    private val clock: () -> Long = System::currentTimeMillis,
    /** How long to wait after each break in a row without a byte in between. */
    private val pausesMs: List<Long> = PAUSES_MS,
    /** How many bytes this device has left. The folder is not there before the first download. */
    private val room: () -> Long = { generateSequence(root, File::getParentFile).first(File::exists).usableSpace },
) {
    private val transfer = FileTransfer(client)
    private val _states = MutableStateFlow<Map<DownloadKey, DownloadState>>(emptyMap())
    val states: StateFlow<Map<DownloadKey, DownloadState>> = _states.asStateFlow()
    private val _tickets = MutableStateFlow<List<DownloadTicket>>(emptyList())

    /** What is not finished, in the order it runs. */
    val tickets: StateFlow<List<DownloadTicket>> = _tickets.asStateFlow()
    private val _outlook = MutableStateFlow(Outlook.Idle)
    val outlook: StateFlow<Outlook> = _outlook.asStateFlow()

    private val lock = Any()
    private var worker: Job? = null
    private var running: Pair<DownloadKey, Job>? = null
    private val nudges = Channel<Unit>(Channel.CONFLATED)
    private val restored: Job by lazy { scope.launch(io) { readDisk() } }

    /** Breaks in a row of one download, and when it is worth trying again. */
    private data class Patience(val breaks: Int, val untilMs: Long)

    private val patience = ConcurrentHashMap<DownloadKey, Patience>()

    /**
     * Finds the downloads of earlier sessions, finished or not. Copies from before profile scoping cannot
     * be attributed to a profile and stay hidden. A partial file without a ticket belongs to nothing, and
     * may hold gigabytes, so it goes.
     */
    fun restore(): Job = restored

    private fun readDisk() {
        val files = root.walkTopDown().maxDepth(SCOPED_DEPTH).filter { it.isFile }.toList()
        val done = files.filter { it.extension == METADATA }.mapNotNull { meta ->
            val record = read(meta, DownloadRecord.serializer()) ?: return@mapNotNull null
            if (record.key.ratingKey != record.item.ratingKey) return@mapNotNull null
            val media = mediaFile(record.key, record.item)
            // A record only counts where its own key says it lives, so a moved file never changes owner.
            if (media.isFile && metadataFile(record.key) == meta) record.key to DownloadState.Done(record, media) else null
        }.toMap()
        val waiting = files.filter { it.extension == TICKET }.mapNotNull { file ->
            read(file, DownloadTicket.serializer())?.takeIf { ticketFile(it.key) == file && it.key !in done }
        }.filterNot { isWhole(it) && keep(it, partFile(it.key, it.record.item)) == Step.Finished }.sortedBy { it.addedAtMs }
        val parts = waiting.map { partFile(it.key, it.record.item) }.toSet()
        files.filter { (it.extension == PART && it !in parts) || (it.extension == TICKET && waiting.none { ticket -> ticketFile(ticket.key) == it }) }
            .filter { file -> _tickets.value.none { partFile(it.key, it.record.item) == file || ticketFile(it.key) == file } }
            .forEach(File::delete)
        _tickets.update { current -> waiting.filter { old -> current.none { it.key == old.key } } + current }
        _states.update { current -> done + waiting.associate { it.key to resting(it) } + current }
    }

    /** Whether all of [ticket]'s file is here, and only its record was not. What the power going may have taken is cut off the partial file. */
    private fun isWhole(ticket: DownloadTicket): Boolean {
        val part = partFile(ticket.key, ticket.record.item)
        val media = mediaFile(ticket.key, ticket.record.item)
        if (!part.isFile && media.isFile) media.renameTo(part)
        val safe = ticket.safeBytes ?: return false
        try {
            if (part.length() > safe) RandomAccessFile(part, "rw").use { it.setLength(safe) }
        } catch (_: IOException) {
            // Going on behind bytes that may be missing would damage the film without a word.
            part.delete()
        }
        return part.isFile && part.length() == ticket.file?.size
    }

    private fun <T> read(file: File, serializer: KSerializer<T>): T? = try {
        PlexJson.decodeFromString(serializer, file.readText())
    } catch (_: IllegalArgumentException) {
        null
    } catch (_: IOException) {
        null
    }

    /** How [ticket] shows while nothing works on it. */
    private fun resting(ticket: DownloadTicket): DownloadState {
        val kept = partFile(ticket.key, ticket.record.item).length()
        val failure = ticket.failure ?: return DownloadState.Waiting(DownloadState.Waiting.Why.Turn, kept, ticket.file?.size)
        return DownloadState.Failed(PlexError.Download(ticket.key.ratingKey, failure.message, failure.details), kept)
    }

    /** The completed offline copy for [key], if there is one. */
    fun local(key: DownloadKey): DownloadState.Done? = _states.value[key] as? DownloadState.Done

    /**
     * Queues [item]. One that stopped goes on where it was; one that is finished or under way is left
     * alone. The server converts it first when this device cannot play the original.
     */
    suspend fun start(key: DownloadKey, serverName: String, item: MediaItem) {
        if (key.ratingKey != item.ratingKey || key.profileUuid.isBlank() || key.serverMachineId.isBlank()) {
            val error = PlexError.Download(key.ratingKey, "\"${item.title}\" was not downloaded, because Multiplex could not tell which profile it is for. Open it from your server, then try again.")
            _states.update { it + (key to DownloadState.Failed(error)) }
            return
        }
        withContext(io) {
            restored.join()
            if (_states.value[key] is DownloadState.Done) return@withContext
            val known = _tickets.value.firstOrNull { it.key == key }
            if (known != null && known.failure == null) {
                patience.remove(key)
                return@withContext work()
            }
            val ticket = known?.let { renewed(it, item) } ?: DownloadTicket(DownloadRecord(key, serverName, item), clock(), OfflineConversions.isNeeded(item, decoders))
            patience.remove(key)
            _tickets.update { all -> all.filterNot { it.key == key } + ticket }
            if (!save(ticket)) return@withContext fail(ticket, UNWRITABLE)
            _states.update { it + (key to resting(ticket)) }
            work()
        }
    }

    /** The ticket to try again with. A file that was replaced can have another address, and then nothing of the first is of use. */
    private fun renewed(ticket: DownloadTicket, item: MediaItem): DownloadTicket {
        val old = ticket.record.item
        if (item.firstPart == null || item.firstPart?.key == old.firstPart?.key) return ticket.copy(failure = null, restarts = 0)
        partFile(ticket.key, old).delete()
        return ticket.copy(
            record = ticket.record.copy(item = item),
            converts = OfflineConversions.isNeeded(item, decoders),
            conversion = null,
            file = null,
            failure = null,
            original = null,
            restarts = 0,
        )
    }

    /** How much is still to come, when every unfinished file has a known size. */
    fun missingBytes(): Long? = _tickets.value.filter { it.failure == null }.sumOf { ticket ->
        val size = ticket.file?.size ?: return null
        size - partFile(ticket.key, ticket.record.item).length()
    }

    /** What [items] of [scope] need and what there is, when they do not fit beside what is on its way already. Files of unknown size, and those the server converts first, are not counted. */
    fun shortOfRoom(scope: OfflineScope, items: List<MediaItem>): Pair<Long, Long>? {
        fun size(item: MediaItem) = if (OfflineConversions.isNeeded(item, decoders)) 0 else item.firstPart?.size ?: 0
        val keys = items.mapTo(HashSet()) { scope.key(it.ratingKey) }
        val others = _tickets.value.filter { it.key !in keys }.sumOf { ticket ->
            ((ticket.file?.size ?: if (ticket.converts) 0 else size(ticket.record.item)) - partFile(ticket.key, ticket.record.item).length()).coerceAtLeast(0)
        }
        val needed = items.sumOf(::size)
        val free = (room() - others).coerceAtLeast(0)
        return if (needed > free) needed to free else null
    }

    /** Whether something of [profileUuid] waits to go on. */
    fun hasWork(profileUuid: String): Boolean = _tickets.value.any { it.failure == null && it.key.profileUuid == profileUuid }

    /** Gets everything going that can run. Harmless at any time. */
    fun work() {
        synchronized(lock) {
            nudges.trySend(Unit)
            if (worker?.isActive == true) return
            _outlook.value = Outlook.Working
            worker = scope.launch(io) {
                restored.join()
                runQueue()
            }
        }
    }

    /** Nobody is signed in, or somebody else is. What is unfinished stays here until its profile is back. */
    fun stop() {
        synchronized(lock) {
            worker?.cancel()
            worker = null
            running = null
            _outlook.value = Outlook.Idle
        }
        account.forgetServers()
        _states.update { states -> states + _tickets.value.associate { it.key to resting(it) } }
    }

    /** Ends the download of [key] and removes everything there is of it. */
    suspend fun delete(key: DownloadKey) {
        restored.join()
        val ticket = _tickets.value.firstOrNull { it.key == key }
        _tickets.update { all -> all.filterNot { it.key == key } }
        synchronized(lock) { running?.takeIf { it.first == key }?.second }?.cancelAndJoin()
        patience.remove(key)
        _states.update { it - key }
        withContext(io) {
            val stem = stem(key.ratingKey)
            scopeDir(key.scope).listFiles { file -> file.name.startsWith("$stem.") }.orEmpty().forEach(File::delete)
        }
        if (ticket != null) discardConversion(ticket)
    }

    private suspend fun runQueue() {
        while (true) {
            val waiting = _tickets.value.filter { it.failure == null && it.key.profileUuid == account.profileUuid }
            if (waiting.isEmpty()) break
            if (!online.value) {
                waiting.forEach { wait(it, DownloadState.Waiting.Why.Network) }
                _outlook.value = Outlook.Stuck
                online.first { it }
                patience.clear()
                continue
            }
            val now = clock()
            // A short pause is waited out; one that is stuck lets the others go first.
            val next = waiting.firstOrNull { (patience[it.key]?.untilMs ?: 0) <= now + SHORT_MS }
            if (next == null) {
                _outlook.value = Outlook.Stuck
                pause(waiting.minOf { patience[it.key]?.untilMs ?: 0 } - now)
                continue
            }
            patience[next.key]?.let { pause(it.untilMs - now) }
            coroutineScope {
                val job = launch(start = CoroutineStart.LAZY) { advance(next) }
                synchronized(lock) { running = next.key to job }
                // It may have been cancelled while it waited its turn.
                if (_tickets.value.any { it.key == next.key }) job.join() else job.cancel()
                synchronized(lock) { running = null }
            }
        }
        _outlook.value = Outlook.Idle
    }

    /** Waits, but not once somebody asks for work: a viewer who tries again, or a network that is back. */
    private suspend fun pause(ms: Long) {
        if (ms <= 0) return
        while (nudges.tryReceive().isSuccess) Unit
        withTimeoutOrNull(ms) { nudges.receive() } ?: return
        patience.replaceAll { _, old -> old.copy(untilMs = 0) }
    }

    private fun wait(ticket: DownloadTicket, why: DownloadState.Waiting.Why) =
        _states.update { it + (ticket.key to DownloadState.Waiting(why, partFile(ticket.key, ticket.record.item).length(), ticket.file?.size)) }

    /** What came of one try. */
    private sealed interface Step {
        data object Finished : Step

        data object Broken : Step

        /** It begins again, on a server that answers. */
        data object Anew : Step

        data class Over(val ticket: DownloadTicket, val why: String, val details: String? = null) : Step
    }

    private suspend fun advance(ticket: DownloadTicket) {
        val part = partFile(ticket.key, ticket.record.item)
        val before = part.length()
        val step = attempt(ticket, part)
        if (step == Step.Finished || part.length() > before) answered(ticket.key.serverMachineId)
        when (step) {
            Step.Finished -> patience.remove(ticket.key)
            Step.Anew -> patience.remove(ticket.key)
            is Step.Over -> fail(step.ticket, step.why, step.details)
            Step.Broken -> {
                val breaks = if (part.length() > before) 1 else (patience[ticket.key]?.breaks ?: 0) + 1
                patience[ticket.key] = Patience(breaks, clock() + pausesMs[minOf(breaks, pausesMs.size) - 1])
                if (breaks > QUIET_BREAKS) {
                    account.forgetServers()
                    val current = _tickets.value.firstOrNull { it.key == ticket.key } ?: return
                    wait(current, if (online.value) DownloadState.Waiting.Why.Server else DownloadState.Waiting.Why.Network)
                }
            }
        }
    }

    /** This server sends again, so nothing else from it has to wait out its pause. */
    private fun answered(machineIdentifier: String) {
        val others = _tickets.value.filter { it.key.serverMachineId == machineIdentifier && patience.remove(it.key) != null && it.failure == null }
        others.forEach { wait(it, DownloadState.Waiting.Why.Turn) }
    }

    private suspend fun attempt(first: DownloadTicket, part: File): Step {
        var ticket = first
        val (key, serverName, item) = ticket.record
        val server = when (val found = account.server(key.serverMachineId)) {
            is PlexResult.Err -> return Step.Broken
            is PlexResult.Ok -> found.value
        }
        if (_states.value[key].let { it !is DownloadState.Running && it !is DownloadState.Preparing }) {
            _states.update { it + (key to if (ticket.converts && ticket.file == null) DownloadState.Preparing(0f) else DownloadState.Running(part.length(), ticket.file?.size)) }
        }
        _outlook.value = Outlook.Working
        val url = if (ticket.converts) {
            val place = ticket.conversion ?: when (val started = conversions.start(server, item, decoders)) {
                is PlexResult.Err -> return started.error.let { if (it is PlexError.Download) Step.Over(ticket, it.message, it.details) else Step.Broken }
                is PlexResult.Ok -> started.value.also { copy ->
                    ticket = ticket.copy(conversion = copy.place, record = ticket.record.copy(item = copy.item), original = item)
                    if (!save(ticket)) return Step.Over(ticket, UNWRITABLE)
                }.place
            }
            val copy = OfflineConversion(place.queue, place.id, ticket.record.item)
            when (val ready = conversions.await(server, copy) { progress -> _states.update { it + (key to DownloadState.Preparing(progress)) } }) {
                is PlexResult.Err -> return ready.error.let { error ->
                    if (error !is PlexError.Download) return Step.Broken
                    discardConversion(ticket)
                    Step.Over(ticket.convertedAnew(), error.message, error.details)
                }
                is PlexResult.Ok -> if (ready.value) conversions.fileUrl(server, copy) else return anew(ticket, part, serverName)
            }
        } else {
            LibraryClient.downloadUrl(server, item)
        }
        val address = when (url) {
            is PlexResult.Err -> return Step.Over(ticket, url.error.message, url.error.details)
            is PlexResult.Ok -> url.value
        }
        val dir = scopeDir(key.scope)
        if (!dir.isDirectory && !dir.mkdirs()) return Step.Over(ticket, UNWRITABLE)
        // Converting may have renamed the file.
        val target = partFile(key, ticket.record.item)
        val outcome = transfer.fetch(
            address, target, ticket.file, startsOver = !ticket.converts,
            onFile = { file ->
                ticket = ticket.copy(file = file, safeBytes = 0)
                save(ticket)
            },
            onBytes = { received, total -> _states.update { it + (key to DownloadState.Running(received, total)) } },
            onSafe = { bytes ->
                ticket = ticket.copy(safeBytes = bytes)
                save(ticket)
            },
        )
        return when (outcome) {
            FileTransfer.Outcome.Whole -> keep(ticket, target)
            is FileTransfer.Outcome.Broken -> Step.Broken
            is FileTransfer.Outcome.Refused -> if (ticket.converts && outcome.code in GONE) anew(ticket, target, serverName) else Step.Over(ticket, refusal(outcome.code, serverName), "HTTP ${outcome.code}")
            is FileTransfer.Outcome.Unwritable -> Step.Over(ticket, UNWRITABLE, outcome.details)
            FileTransfer.Outcome.OnlyFromTheStart -> anew(ticket, target, serverName)
        }
    }

    /**
     * Has the server convert the file once more, from the start: it forgets its copies when it restarts,
     * and cannot send the rest of one. Not without end, for a server that never gets through with it.
     */
    private fun anew(ticket: DownloadTicket, part: File, serverName: String): Step {
        part.delete()
        discardConversion(ticket)
        val next = ticket.convertedAnew()
        if (ticket.restarts >= MAX_RESTARTS) return Step.Over(next, "the connection broke off again and again, and a file that $serverName converted cannot go on from the middle. Try again to start over.")
        if (!save(next)) return Step.Over(next, UNWRITABLE)
        wait(next, DownloadState.Waiting.Why.Turn)
        return Step.Anew
    }

    private fun refusal(code: Int, serverName: String): String = when (code) {
        HTTP_UNAUTHORIZED, HTTP_FORBIDDEN -> "$serverName does not let this profile download it. The server's owner can change that."
        HTTP_NOT_FOUND, HTTP_GONE -> "$serverName no longer has this file."
        else -> "$serverName would not send it. Try again in a moment."
    }

    /** Makes [part] the finished copy. The record comes first: without the media beside it, it counts for nothing. */
    private fun keep(ticket: DownloadTicket, part: File): Step {
        val (key, _, item) = ticket.record
        val media = mediaFile(key, item)
        try {
            metadataFile(key).replaceDurably(PlexJson.encodeToString(DownloadRecord.serializer(), ticket.record))
            part.renameDurably(media)
        } catch (e: IOException) {
            return Step.Over(ticket, UNWRITABLE, e.message)
        }
        ticketFile(key).delete()
        _tickets.update { all -> all.filterNot { it.key == key } }
        _states.update { it + (key to DownloadState.Done(ticket.record, media)) }
        discardConversion(ticket)
        return Step.Finished
    }

    private fun fail(ticket: DownloadTicket, why: String, details: String? = null) {
        if (!isWanted(ticket)) return
        val title = "\"${ticket.record.item.title}\""
        val failure = DownloadFailure(if (why.startsWith(title) || why.contains(title)) why else "$title was not downloaded: $why", details)
        val failed = ticket.copy(failure = failure)
        save(failed)
        _states.update { it + (ticket.key to resting(failed)) }
    }

    /** False once the viewer has cancelled it. */
    private fun isWanted(ticket: DownloadTicket) = _tickets.value.any { it.key == ticket.key }

    /** Whether [ticket] is on disk. One that was cancelled meanwhile stays gone. */
    private fun save(ticket: DownloadTicket): Boolean {
        if (!isWanted(ticket)) return true
        _tickets.update { all -> all.map { if (it.key == ticket.key) ticket else it } }
        val file = ticketFile(ticket.key)
        return try {
            file.parentFile?.mkdirs()
            file.replaceDurably(PlexJson.encodeToString(DownloadTicket.serializer(), ticket))
            true
        } catch (_: IOException) {
            false
        }
    }

    /** Outlives the download, so the server never keeps converting for nobody. It expires there by itself if this fails. */
    private fun discardConversion(ticket: DownloadTicket) {
        val place = ticket.conversion ?: return
        scope.launch(io) {
            val server = (account.server(ticket.key.serverMachineId) as? PlexResult.Ok)?.value ?: return@launch
            conversions.discard(server, OfflineConversion(place.queue, place.id, ticket.record.item))
        }
    }

    private fun scopeDir(scope: OfflineScope): File = File(File(root, stem(scope.profileUuid)), stem(scope.serverMachineId))

    private fun extension(item: MediaItem): String {
        val raw = item.firstPart?.container ?: item.media.firstOrNull()?.container
        return raw?.lowercase()?.filter(Char::isLetterOrDigit)?.takeIf { it.isNotEmpty() && it != METADATA && it != TICKET } ?: "bin"
    }

    private fun mediaFile(key: DownloadKey, item: MediaItem): File = File(scopeDir(key.scope), "${stem(key.ratingKey)}.${extension(item)}")

    private fun partFile(key: DownloadKey, item: MediaItem): File = File(scopeDir(key.scope), "${stem(key.ratingKey)}.${extension(item)}.$PART")

    private fun metadataFile(key: DownloadKey): File = File(scopeDir(key.scope), "${stem(key.ratingKey)}.$METADATA")

    private fun ticketFile(key: DownloadKey): File = File(scopeDir(key.scope), "${stem(key.ratingKey)}.$TICKET")

    companion object {
        private const val METADATA = "json"
        private const val PART = "part"
        private const val TICKET = "ticket"
        private const val UNWRITABLE = "this device could not save it. Free up some space, then try again to go on from here."

        /** At once the first time: a server that ended the file for its own reasons sends the rest right away. */
        private val PAUSES_MS = listOf(0L, 1_000, 2_000, 4_000, 8_000, 15_000, 30_000, 60_000)

        /** Breaks in a row that pass without a word. */
        private const val QUIET_BREAKS = 3
        private const val SHORT_MS = 4_000L
        private const val HTTP_UNAUTHORIZED = 401
        private const val HTTP_FORBIDDEN = 403
        private const val HTTP_NOT_FOUND = 404
        private const val HTTP_GONE = 410
        private val GONE = setOf(HTTP_NOT_FOUND, HTTP_GONE)

        /** How often a file is converted anew before the viewer has to ask. */
        private const val MAX_RESTARTS = 3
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
