package gg.multiplex.android.playback

/** Media3 cue anchors: which edge (or the middle) of the cue sits on its position or line. */
enum class CueAnchor { Start, Middle, End }

/**
 * Media3 `Cue` geometry as fractions of the video frame. Null fields were unset on the cue;
 * an image cue without any falls back to bottom-center.
 */
data class CueGeometry(
    val position: Float? = null,
    val positionAnchor: CueAnchor = CueAnchor.Middle,
    val line: Float? = null,
    val lineAnchor: CueAnchor = CueAnchor.Start,
    val width: Float? = null,
    val height: Float? = null,
)

/** A rectangle in the overlay's coordinates (pixels). */
data class CueRect(val left: Float, val top: Float, val width: Float, val height: Float)

object CueLayout {
    /** Share of the frame height an image cue without size information may take. */
    private const val FALLBACK_MAX_HEIGHT = 1f / 3

    /** The centered, aspect-fitted video frame inside a [width] x [height] container. */
    fun videoFrame(width: Float, height: Float, aspectRatio: Float?): CueRect {
        if (aspectRatio == null || aspectRatio <= 0f || width <= 0f || height <= 0f) return CueRect(0f, 0f, maxOf(0f, width), maxOf(0f, height))
        return if (width / height > aspectRatio) {
            val frameWidth = height * aspectRatio
            CueRect((width - frameWidth) / 2, 0f, frameWidth, height)
        } else {
            val frameHeight = width / aspectRatio
            CueRect(0f, (height - frameHeight) / 2, width, frameHeight)
        }
    }

    /**
     * Places a [bitmapWidth] x [bitmapHeight] image cue inside [frame], scaled with the frame and
     * never outside it. Unset geometry centers the cue [bottomInset] above the frame's bottom,
     * at most the frame's width and a third of its height.
     */
    fun place(geometry: CueGeometry, bitmapWidth: Int, bitmapHeight: Int, frame: CueRect, bottomInset: Float): CueRect {
        if (frame.width <= 0f || frame.height <= 0f || bitmapWidth <= 0 || bitmapHeight <= 0) return CueRect(frame.left, frame.top, 0f, 0f)
        val aspect = bitmapWidth.toFloat() / bitmapHeight
        val requestedWidth = geometry.width?.times(frame.width)
        val requestedHeight = geometry.height?.times(frame.height)
        val (width, height) = when {
            requestedWidth != null && requestedHeight != null -> requestedWidth to requestedHeight
            requestedWidth != null -> requestedWidth to requestedWidth / aspect
            requestedHeight != null -> requestedHeight * aspect to requestedHeight
            else -> {
                val capped = minOf(frame.width / aspect, frame.height * FALLBACK_MAX_HEIGHT)
                capped * aspect to capped
            }
        }
        val scale = minOf(1f, frame.width / width, frame.height / height)
        val w = width * scale
        val h = height * scale
        val x = geometry.position?.let { it * frame.width - offset(w, geometry.positionAnchor) } ?: ((frame.width - w) / 2)
        val y = geometry.line?.let { it * frame.height - offset(h, geometry.lineAnchor) } ?: (frame.height - h - bottomInset)
        return CueRect(frame.left + x.coerceIn(0f, frame.width - w), frame.top + y.coerceIn(0f, frame.height - h), w, h)
    }

    private fun offset(extent: Float, anchor: CueAnchor): Float = when (anchor) {
        CueAnchor.Start -> 0f
        CueAnchor.Middle -> extent / 2
        CueAnchor.End -> extent
    }
}
