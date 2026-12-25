package gg.multiplex.android.playback

import androidx.media3.common.C
import androidx.media3.common.PlaybackException
import gg.multiplex.core.playback.PlaybackFault

/** The stream at [url] stopped the player because of [fault]. */
data class StreamFailure(val url: String, val fault: PlaybackFault) {
    companion object {
        /** Sorts a Media3 error code. [rendererType] is the `C.TRACK_TYPE_*` of the renderer that failed, if one did. */
        fun fault(errorCode: Int, rendererType: Int?): PlaybackFault = when (errorCode) {
            PlaybackException.ERROR_CODE_DECODER_INIT_FAILED,
            PlaybackException.ERROR_CODE_DECODER_QUERY_FAILED,
            PlaybackException.ERROR_CODE_DECODING_FAILED,
            PlaybackException.ERROR_CODE_DECODING_FORMAT_EXCEEDS_CAPABILITIES,
            PlaybackException.ERROR_CODE_DECODING_FORMAT_UNSUPPORTED,
            -> when (rendererType) {
                C.TRACK_TYPE_AUDIO -> PlaybackFault.AudioDecoder
                C.TRACK_TYPE_VIDEO, null -> PlaybackFault.VideoDecoder
                // Converting the picture or sound would not fix subtitles or metadata.
                else -> PlaybackFault.Other
            }
            PlaybackException.ERROR_CODE_PARSING_CONTAINER_MALFORMED,
            PlaybackException.ERROR_CODE_PARSING_CONTAINER_UNSUPPORTED,
            PlaybackException.ERROR_CODE_IO_READ_POSITION_OUT_OF_RANGE,
            -> PlaybackFault.File
            PlaybackException.ERROR_CODE_IO_NETWORK_CONNECTION_FAILED,
            PlaybackException.ERROR_CODE_IO_NETWORK_CONNECTION_TIMEOUT,
            PlaybackException.ERROR_CODE_IO_BAD_HTTP_STATUS,
            PlaybackException.ERROR_CODE_IO_FILE_NOT_FOUND,
            -> PlaybackFault.Connection
            else -> PlaybackFault.Other
        }
    }
}
