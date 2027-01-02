package gg.multiplex.android

import android.content.SharedPreferences
import coil3.EventListener
import coil3.ImageLoader
import coil3.intercept.Interceptor
import coil3.request.CachePolicy
import coil3.request.ErrorResult
import coil3.request.ImageRequest
import coil3.request.ImageResult
import coil3.request.SuccessResult
import gg.multiplex.core.media.PictureAddress
import gg.multiplex.core.reach.Servers
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicInteger
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/**
 * Finds pictures of servers again on this device by what they show, whatever address and token the
 * server has by now. A server that is gone is not asked. What it cannot send is drawn from another size
 * of the same picture, if there is one.
 */
class Pictures(private val servers: Servers, private val saved: SharedPreferences, private val loader: () -> ImageLoader) : Interceptor {
    /** The sizes pictures were asked for in, also before this start. There are few: one for each kind of tile and window. */
    private val sizes: MutableSet<Pair<Int, Int>> by lazy {
        ConcurrentHashMap.newKeySet<Pair<Int, Int>>().apply {
            saved.getStringSet(SIZES, null).orEmpty().forEach { size ->
                val (width, height) = size.split('x').map { it.toIntOrNull() ?: 0 }.takeIf { it.size == 2 } ?: return@forEach
                add(width to height)
            }
        }
    }

    private fun remember(size: Pair<Int, Int>) {
        if (sizes.add(size) && sizes.size <= MOST_SIZES) saved.edit().putStringSet(SIZES, sizes.map { (width, height) -> "${width}x$height" }.toSet()).apply()
    }

    override suspend fun intercept(chain: Interceptor.Chain): ImageResult {
        val address = PictureAddress.parse(chain.request.data.toString()) ?: return chain.proceed()
        remember(address.width to address.height)
        val canAsk = address.canBeAsked && address.machineIdentifier !in servers.known.value.gone
        val result = chain.proceed(address.key, canAsk)
        if (result is SuccessResult) return result.also { shown[address.picture] = address.key }
        val smaller = shown[address.picture]
        val others = listOfNotNull(smaller) + sizes.sortedByDescending { (width, _) -> width }.map { (width, height) -> address.keyAt(width, height) }
        for (key in others.distinct()) {
            if (key == address.key || !isKept(key)) continue
            val other = chain.proceed(key, canAsk = false)
            if (other is SuccessResult) return other
        }
        return result
    }

    private suspend fun Interceptor.Chain.proceed(key: String, canAsk: Boolean): ImageResult =
        withRequest(
            request.newBuilder().memoryCacheKey(key).diskCacheKey(key)
                .networkCachePolicy(if (canAsk) request.networkCachePolicy else CachePolicy.DISABLED)
                .build(),
        ).proceed()

    private suspend fun isKept(key: String): Boolean = withContext(Dispatchers.IO) { loader().diskCache?.openSnapshot(key)?.also { it.close() } != null }

    companion object {
        private const val SIZES = "sizes"
        private const val MOST_SIZES = 64

        /** By picture, the key of what was drawn of it last. */
        private val shown = ConcurrentHashMap<String, String>()

        /** Something to draw while the picture at [address] is on its way. */
        fun meanwhile(address: String?): String? = address?.let(PictureAddress::parse)?.let { shown[it.picture] }
    }
}

/** Counts the pictures that are on their way to the screen. */
class PictureCount : EventListener() {
    private val open = AtomicInteger()
    val isNone: Boolean get() = open.get() <= 0

    override fun onStart(request: ImageRequest) {
        open.incrementAndGet()
    }

    override fun onCancel(request: ImageRequest) = ended()

    override fun onError(request: ImageRequest, result: ErrorResult) = ended()

    override fun onSuccess(request: ImageRequest, result: SuccessResult) = ended()

    private fun ended() {
        open.decrementAndGet()
    }
}
