package gg.multiplex.android

import android.app.Application
import coil3.ImageLoader
import coil3.PlatformContext
import coil3.SingletonImageLoader
import coil3.disk.DiskCache
import coil3.network.okhttp.OkHttpNetworkFetcherFactory
import okio.Path.Companion.toOkioPath

open class MultiplexApplication : Application(), SingletonImageLoader.Factory {
    open val graph: AppGraph by lazy { AppGraph(this) }

    val picturesOnTheWay = PictureCount()

    /** Coil 3 shares the Plex OkHttp client; hardware bitmaps stay enabled for poster grids. */
    override fun newImageLoader(context: PlatformContext): ImageLoader =
        ImageLoader.Builder(context)
            .components {
                add(Pictures(graph.servers, getSharedPreferences("pictures", MODE_PRIVATE)) { SingletonImageLoader.get(context) })
                add(OkHttpNetworkFetcherFactory(callFactory = { graph.okHttp }))
            }
            .eventListener(picturesOnTheWay)
            .diskCache { DiskCache.Builder().directory(context.cacheDir.resolve("coil3_disk_cache").toOkioPath()).maximumMaxSizeBytes(PICTURES_BYTES).build() }
            .build()

    private companion object {
        /** Room for the posters of a few thousand titles, out of at most a fiftieth of what is free. */
        const val PICTURES_BYTES = 512L * 1024 * 1024
    }
}
