package gg.multiplex.core.media

import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File
import java.io.IOException
import java.security.MessageDigest

/**
 * What servers answered before, to show at once and while they do not answer. Kept in [folder] by
 * profile, server and request, so that no profile ever reads what another one saw. The names of
 * files tell nothing. Beyond [limitBytes] what was not used for longest goes first. Never holds a token.
 */
class KeptAnswers(folder: File, private val scope: CoroutineScope, private val limitBytes: Long = LIMIT_BYTES, io: CoroutineDispatcher = Dispatchers.IO) {
    private val disk = io.limitedParallelism(1)
    private val home = File(folder, VERSION)
    private var bytes: Long? = null

    /** What is asked before a [wipe] is not written after it. */
    @Volatile
    var season = 0
        private set

    init {
        // What another version wrote is not read, so it only takes up room.
        scope.launch(disk) { folder.listFiles().orEmpty().filter { it != home }.forEach { it.deleteRecursively() } }
    }

    suspend fun read(profile: String, server: String, request: String): String? = withContext(disk) {
        val file = file(profile, server, request)
        try {
            if (file.isFile) file.readText().also { file.setLastModified(System.currentTimeMillis()) } else null
        } catch (_: IOException) {
            null
        }
    }

    /** Keeps [answer] unless there was a [wipe] since [asked]. It takes its time: nobody waits for it. */
    fun keep(profile: String, server: String, request: String, answer: String, secret: String, asked: Int = season) {
        scope.launch(disk) {
            if (asked != season) return@launch
            val clean = withoutSecrets(answer, secret).toByteArray()
            if (clean.size > limitBytes / 8) return@launch
            val file = file(profile, server, request)
            val before = file.length()
            try {
                file.parentFile?.mkdirs()
                val temp = File(file.parentFile, "${file.name}.tmp")
                temp.writeBytes(clean)
                if (!temp.renameTo(file)) temp.delete()
            } catch (_: IOException) {
                // A full device keeps nothing. The server still has it.
                return@launch
            }
            val known = bytes?.let { it + file.length() - before } ?: files().sumOf(File::length)
            bytes = if (known > limitBytes) trim() else known
        }
    }

    /** For what cannot be read: it would fail the next time too. */
    fun drop(profile: String, server: String, request: String) {
        scope.launch(disk) {
            file(profile, server, request).delete()
            bytes = null
        }
    }

    fun wipe() {
        season++
        scope.launch(disk) {
            home.deleteRecursively()
            bytes = null
        }
    }

    private fun files(): List<File> = home.walk().filter(File::isFile).toList()

    /** Leaves room for some more, so that not every answer has to make its own. */
    private fun trim(): Long {
        val all = files().sortedBy(File::lastModified)
        var left = all.sumOf(File::length)
        for (file in all) {
            if (left <= limitBytes * 3 / 4) break
            val size = file.length()
            if (file.delete()) left -= size
        }
        return left
    }

    private fun file(profile: String, server: String, request: String) = File(File(home, digest(profile)), digest("$server $request"))

    companion object {
        /** Goes up when older answers must not be read any more. */
        const val VERSION = "v1"
        private const val LIMIT_BYTES = 48L * 1024 * 1024
        private val IN_ADDRESS = Regex("""((?:X-Plex-Token|authToken|accessToken)(?:=|%3D|"\s*:\s*"))[^&"\\%\s]+""", RegexOption.IGNORE_CASE)

        internal fun withoutSecrets(answer: String, secret: String): String =
            (if (secret.isEmpty()) answer else answer.replace(secret, "")).replace(IN_ADDRESS, "$1")

        private fun digest(text: String): String =
            MessageDigest.getInstance("SHA-256").digest(text.toByteArray()).joinToString("") { "%02x".format(it) }.take(40)
    }
}
