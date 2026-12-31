package gg.multiplex.core.media

import kotlin.math.roundToInt
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull

/**
 * A picture on a server, apart from how that server is reached today. An address holds the access
 * token and the server's place on the network, and neither may decide whether a picture that is on
 * this device already is found again. Which server it is of stands in the fragment, which is never sent.
 */
class PictureAddress private constructor(val machineIdentifier: String, private val url: HttpUrl) {
    /** What it is kept by: the server, the picture and the size. */
    val key: String get() = "$machineIdentifier ${sized(width, height)}"

    val width: Int get() = url.queryParameter(WIDTH)?.toIntOrNull() ?: 0
    val height: Int get() = url.queryParameter(HEIGHT)?.toIntOrNull() ?: 0

    /** Whether the server could be asked for it. */
    val canBeAsked: Boolean get() = !url.queryParameter(TOKEN).isNullOrEmpty()

    /** The same picture in any size. */
    val picture: String get() = "$machineIdentifier ${sized(null, null)}"

    /** Where the same picture is in another size. */
    fun resized(width: Float, height: Float): String =
        url.newBuilder().setQueryParameter(WIDTH, width.roundToInt().toString()).setQueryParameter(HEIGHT, height.roundToInt().toString()).build().toString()

    fun keyAt(width: Int, height: Int): String = "$machineIdentifier ${sized(width, height)}"

    private fun sized(width: Int?, height: Int?): String = url.newBuilder().removeAllQueryParameters(TOKEN).fragment(null).apply {
        removeAllQueryParameters(WIDTH)
        removeAllQueryParameters(HEIGHT)
        if (width != null && height != null) addQueryParameter("size", "${width}x$height")
    }.build().let { "${it.encodedPath}?${it.encodedQuery}" }

    companion object {
        private const val TOKEN = "X-Plex-Token"
        private const val WIDTH = "width"
        private const val HEIGHT = "height"

        /** Null for a picture that no server makes, such as a profile photo. */
        fun parse(address: String): PictureAddress? {
            val url = address.toHttpUrlOrNull() ?: return null
            val server = url.fragment?.takeIf(String::isNotEmpty) ?: return null
            return PictureAddress(server, url)
        }
    }
}
