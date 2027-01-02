package gg.multiplex.android

import android.app.Application
import coil3.ImageLoader
import coil3.PlatformContext
import coil3.SingletonImageLoader
import coil3.network.okhttp.OkHttpNetworkFetcherFactory

open class MultiplexApplication : Application(), SingletonImageLoader.Factory {
    open val graph: AppGraph by lazy { AppGraph(this) }

    /** Coil 3 shares the Plex OkHttp client; hardware bitmaps stay enabled for poster grids. */
    override fun newImageLoader(context: PlatformContext): ImageLoader =
        ImageLoader.Builder(context)
            .components {
                add(Pictures(graph.servers, getSharedPreferences("pictures", MODE_PRIVATE)) { SingletonImageLoader.get(context) })
                add(OkHttpNetworkFetcherFactory(callFactory = { graph.okHttp }))
            }
            .build()
}
