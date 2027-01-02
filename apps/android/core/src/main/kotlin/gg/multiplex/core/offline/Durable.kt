package gg.multiplex.core.offline

import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.nio.channels.FileChannel
import java.nio.file.StandardOpenOption

/**
 * Puts [text] in this file. If the power goes meanwhile it holds all of [text] or what it held before:
 * the system may keep a new name and lose what was written under it, unless that was forced out first.
 */
@Throws(IOException::class)
fun File.replaceDurably(text: String) {
    val draft = File(parentFile, "$name.tmp")
    try {
        FileOutputStream(draft).use {
            it.write(text.toByteArray())
            it.fd.sync()
        }
        draft.renameDurably(this)
    } finally {
        draft.delete()
    }
}

/** Returns once this file is [target] for good, even if the power goes right after. */
@Throws(IOException::class)
fun File.renameDurably(target: File) {
    if (!renameTo(target)) throw IOException("could not rename $name")
    FileChannel.open(target.absoluteFile.parentFile.toPath(), StandardOpenOption.READ).use { it.force(true) }
}
