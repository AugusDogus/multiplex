package gg.multiplex.android.ui.primitives

import androidx.compose.runtime.staticCompositionLocalOf

/** Resolves a server-relative Plex image path to a sized transcode URL (pixels). */
fun interface ImageResolver {
    fun url(path: String, widthPx: Float, heightPx: Float): String?
}

val LocalImages = staticCompositionLocalOf { ImageResolver { _, _, _ -> null } }
