package gg.multiplex.android.downloads

import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexJson
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.offline.ProgressQueue
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import java.io.File
import java.io.IOException

/** One application-wide store. Serialize restore and writes, and never truncate a valid file. */
class ProgressQueueStore(private val file: File, private val io: CoroutineDispatcher = Dispatchers.IO) {
    private val _queue = MutableStateFlow(ProgressQueue.Empty)
    val queue: StateFlow<ProgressQueue> = _queue.asStateFlow()
    private val writes = Mutex()
    private var loaded = false

    suspend fun load(): PlexResult<Unit> = writes.withLock {
        if (loaded) return PlexResult.ok(Unit)
        withContext(io) {
            try {
                if (file.isFile) _queue.value = PlexJson.decodeFromString(ProgressQueue.serializer(), file.readText())
                loaded = true
                PlexResult.ok(Unit)
            } catch (_: IllegalArgumentException) {
                failure("read the saved progress file")
            } catch (_: IOException) {
                failure("access saved progress")
            }
        }
    }

    suspend fun update(transform: (ProgressQueue) -> ProgressQueue): PlexResult<Unit> = writes.withLock {
        val next = transform(_queue.value)
        if (next == _queue.value) return PlexResult.ok(Unit)
        // Once accepted, finish the atomic write even if a profile or network change cancels sync.
        withContext(io + NonCancellable) {
            _queue.value = next
            val temp = File(file.parentFile, "${file.name}.tmp")
            try {
                temp.writeText(PlexJson.encodeToString(ProgressQueue.serializer(), next))
                if (temp.renameTo(file)) PlexResult.ok(Unit) else failure("save watch progress")
            } catch (_: IOException) {
                failure("save watch progress")
            } finally {
                temp.delete()
            }
        }
    }

    private fun failure(operation: String) = PlexResult.err(
        PlexError.Download("progress", "Your downloads are intact. Check that this device has space left. ($operation)"),
    )
}
