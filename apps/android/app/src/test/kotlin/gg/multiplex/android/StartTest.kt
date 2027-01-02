package gg.multiplex.android

import android.app.UiModeManager
import android.content.ComponentName
import android.content.res.Configuration
import android.os.Looper
import androidx.compose.foundation.text.input.setTextAndPlaceCursorAtEnd
import androidx.lifecycle.viewModelScope
import gg.multiplex.android.playback.PlaybackService
import gg.multiplex.android.ui.Destination
import gg.multiplex.android.ui.Navigator
import gg.multiplex.android.ui.Page
import gg.multiplex.core.auth.Pin
import gg.multiplex.core.auth.PlexAuth
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexHttp
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeoutOrNull
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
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
    fun installKeyStore() = FakeAndroidKeyStore.install()

    @Before
    fun cutOffTheNetwork() = ProxySelector.setDefault(object : ProxySelector() {
        override fun select(uri: URI) = listOf(Proxy(Proxy.Type.HTTP, InetSocketAddress("127.0.0.1", 1)))
        override fun connectFailed(uri: URI, address: SocketAddress, error: IOException) = Unit
    })

    @After
    fun restoreTheNetwork() = ProxySelector.setDefault(proxies)

    private val app get() = RuntimeEnvironment.getApplication() as MultiplexApplication

    /** The app started, once [before] has set its saved state. */
    private fun start(before: CredentialStore.() -> Unit = {}): AppViewModel {
        // Robolectric cannot start the player service.
        shadowOf(app).declareComponentUnbindable(ComponentName(app, PlaybackService::class.java))
        CredentialStore(app, Endpoints.Live).before()
        return AppViewModel(app).also { shadowOf(Looper.getMainLooper()).idle() }
    }

    private val pin = Pin(9, "code-9", expiresAt = "2999-01-01T00:00:00Z")

    @Test
    fun aPhoneStoppedWhilePlexsPageWasOpenGoesOnWaitingForIt() {
        val model = start { pendingPin = pin }
        assertEquals(Phase.SignIn(SignInStep.Browser(PlexAuth(app.graph.plex, PlexHttp(app.graph.okHttp, app.graph.identity)).signInPage(pin).orEmpty())), model.phase.value)

        model.cancelLink()
        assertEquals(Phase.SignIn(SignInStep.Idle), model.phase.value)
        assertNull("cancelled for good", app.graph.credentials.pendingPin)
        model.viewModelScope.cancel()
    }

    @Test
    fun aClosedPageMeansNothingToAnAppNotSigningIn() {
        val model = start()
        model.signInReturned()
        model.signInPageClosed()
        shadowOf(Looper.getMainLooper()).idle()
        assertEquals(Phase.SignIn(SignInStep.Idle), model.phase.value)
        assertNull(model.notice.value)
        model.viewModelScope.cancel()
    }

    @Test
    fun aTelevisionNeverSignsInOnAPage() {
        shadowOf(app.getSystemService(UiModeManager::class.java)).setCurrentModeType(Configuration.UI_MODE_TYPE_TELEVISION)
        val model = start { pendingPin = pin }
        assertEquals(Phase.SignIn(SignInStep.Idle), model.phase.value)
        model.startLink()
        assertEquals(Phase.SignIn(SignInStep.Requesting), model.phase.value)
        assertTrue("no page opens", runBlocking { withTimeoutOrNull(1) { model.signInPages.first() } } == null)
        model.viewModelScope.cancel()
    }

    @Test
    fun aSignedInViewerWaitsForTheServerAndStaysSignedIn() {
        val model = start { saveIdentity("test-token") }

        assertTrue("was ${model.phase.value}", model.phase.value is Phase.Reaching)
        assertEquals("test-token", app.graph.credentials.token)
        model.viewModelScope.cancel()
    }

    @Test
    fun aViewerWhoseKeyIsLostIsAskedToSignInAndToldWhy() {
        val model = start {
            saveIdentity("test-token")
            FakeAndroidKeyStore.keys.clear()
        }

        assertEquals(Phase.SignIn(SignInStep.Idle), model.phase.value)
        assertTrue("was ${model.notice.value}", model.notice.value?.message.orEmpty().startsWith("This device can no longer read its saved sign-in."))
        model.viewModelScope.cancel()
    }

    @Test
    fun whatWasOpenedWhileWaitingStaysOpenOnceTheServerAnswers() {
        val model = start { saveIdentity("test-token") }
        val waiting = Navigator(model)
        waiting.select(Destination.Search)
        waiting.words.setTextAndPlaceCursorAtEnd("silo")
        waiting.push(Page.Settings)
        val nav = Navigator(model, Destination.Library)
        nav.takeOver(waiting)
        assertEquals(Triple(Destination.Search, Page.Settings, "silo"), Triple(nav.destination, nav.page, nav.words.text.toString()))
        assertEquals("the next wait begins on Home", Triple(Destination.Home, null, ""), Triple(waiting.destination, waiting.page, waiting.words.text.toString()))
        nav.takeOver(waiting)
        assertEquals("nothing was opened this time", Destination.Search, nav.destination)
        model.viewModelScope.cancel()
    }

    @Test
    fun aSearchTypedWithoutAServerWaitsForOne() {
        val model = start { saveIdentity("test-token") }
        model.search(" silo ")
        shadowOf(Looper.getMainLooper()).idle()
        assertEquals(SearchState.Searching("silo"), model.search.value)
        model.search("")
        assertEquals(SearchState.Idle, model.search.value)
        model.viewModelScope.cancel()
    }
}
