package gg.multiplex.android

import android.content.ComponentName
import android.os.Looper
import androidx.lifecycle.viewModelScope
import gg.multiplex.android.playback.PlaybackService
import gg.multiplex.core.net.Endpoints
import kotlinx.coroutines.cancel
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import java.io.IOException
import java.net.InetSocketAddress
import java.net.Proxy
import java.net.ProxySelector
import java.net.SocketAddress
import java.net.URI

/** The app's own start, with a network on which nothing answers. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], application = MultiplexApplication::class)
class StartTest {
    private val proxies = ProxySelector.getDefault()

    @Before
    fun cutOffTheNetwork() = ProxySelector.setDefault(object : ProxySelector() {
        override fun select(uri: URI) = listOf(Proxy(Proxy.Type.HTTP, InetSocketAddress("127.0.0.1", 1)))
        override fun connectFailed(uri: URI, address: SocketAddress, error: IOException) = Unit
    })

    @After
    fun restoreTheNetwork() = ProxySelector.setDefault(proxies)

    @Test
    fun aSignedInViewerWaitsForTheServerAndStaysSignedIn() {
        val app = RuntimeEnvironment.getApplication() as MultiplexApplication
        val endpoints = BuildConfig.MULTIPLEX_EMULATOR_ORIGIN.takeIf { it.isNotBlank() }?.let(Endpoints::Emulator) ?: Endpoints.Live
        // Robolectric cannot start the player service.
        shadowOf(app).declareComponentUnbindable(ComponentName(app, PlaybackService::class.java))
        CredentialStore(app, endpoints).saveIdentity("test-token")

        val model = AppViewModel(app)
        shadowOf(Looper.getMainLooper()).idle()

        assertTrue("was ${model.phase.value}", model.phase.value is Phase.Reaching)
        assertEquals("test-token", app.graph.credentials.token)
        model.viewModelScope.cancel()
    }
}
