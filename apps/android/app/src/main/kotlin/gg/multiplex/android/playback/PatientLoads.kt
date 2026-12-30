package gg.multiplex.android.playback

import android.net.Uri
import androidx.annotation.OptIn
import androidx.media3.common.C
import androidx.media3.common.PlaybackException
import androidx.media3.common.util.UnstableApi
import androidx.media3.datasource.HttpDataSource
import androidx.media3.exoplayer.upstream.DefaultLoadErrorHandlingPolicy
import androidx.media3.exoplayer.upstream.LoadErrorHandlingPolicy.FallbackOptions
import androidx.media3.exoplayer.upstream.LoadErrorHandlingPolicy.FallbackSelection
import androidx.media3.exoplayer.upstream.LoadErrorHandlingPolicy.LoadErrorInfo
import gg.multiplex.core.playback.StreamRecovery
import gg.multiplex.core.reach.ServerLoss

/** Null when the server did answer, or when it is something else that went wrong. */
@OptIn(UnstableApi::class)
internal fun serverLoss(error: Throwable): ServerLoss? = generateSequence(error) { it.cause }.filterIsInstance<HttpDataSource.HttpDataSourceException>().firstOrNull()?.let {
    when (it) {
        is HttpDataSource.InvalidResponseCodeException -> ServerLoss.Failing.takeIf { _ -> it.responseCode >= SERVER_ERROR }
        is HttpDataSource.CleartextNotPermittedException, is HttpDataSource.InvalidContentTypeException -> null
        else -> ServerLoss.Silent.takeIf { _ -> it.reason in LOST }
    }
}

private const val SERVER_ERROR = 500

private val LOST = setOf(
    PlaybackException.ERROR_CODE_IO_UNSPECIFIED,
    PlaybackException.ERROR_CODE_IO_NETWORK_CONNECTION_FAILED,
    PlaybackException.ERROR_CODE_IO_NETWORK_CONNECTION_TIMEOUT,
)

/**
 * Keeps asking a server that does not answer, as [recovery] says. Media3 gives up after a few seconds,
 * and then stops the player the next time it stutters, whatever is still loaded. Any other error ends the
 * load after the usual tries, and stops the player only once it needs more.
 *
 * [extras] are files a film plays without, such as subtitles. The film is not kept waiting for them.
 */
@OptIn(UnstableApi::class)
internal class PatientLoads(private val recovery: StreamRecovery, private val extras: Set<Uri>, private val onLoss: () -> Unit) : DefaultLoadErrorHandlingPolicy() {
    private fun lossIn(info: LoadErrorInfo): ServerLoss? = serverLoss(info.exception).takeIf { info.loadEventInfo.dataSpec.uri !in extras }

    /** The tries are counted here: an error over this number would stop the player at once. */
    override fun getMinimumLoadableRetryCount(dataType: Int): Int = Int.MAX_VALUE

    override fun getFallbackSelectionFor(options: FallbackOptions, info: LoadErrorInfo): FallbackSelection? =
        if (lossIn(info) == null) super.getFallbackSelectionFor(options, info) else null

    override fun getRetryDelayMsFor(info: LoadErrorInfo): Long {
        val loss = lossIn(info) ?: return if (info.errorCount > super.getMinimumLoadableRetryCount(info.mediaLoadData.dataType)) C.TIME_UNSET else super.getRetryDelayMsFor(info)
        val delayMs = recovery.retryDelayMs(loss, info.loadEventInfo.loadDurationMs)
        onLoss()
        return delayMs ?: C.TIME_UNSET
    }
}
