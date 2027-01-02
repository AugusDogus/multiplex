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
import gg.multiplex.android.ui.screens.Drawer
import gg.multiplex.core.account.SidebarPins
import gg.multiplex.core.auth.Pin
import gg.multiplex.core.auth.PlexAuth
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.discover.WatchlistItem
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryCategory
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.Section
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.reach.LastVisit
import java.io.IOException
import java.net.InetSocketAddress
import java.net.Proxy
import java.net.ProxySelector
import java.net.SocketAddress
import java.net.URI
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeoutOrNull
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config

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
    fun liveTvKeepsItsPlaceWhenItsServerIsLateOrFailsOnce() {
        val den = VerifiedServer("Den", "den", "https://den.test", "", local = true, relay = false, owned = true)
        val anna = PlexUser(1, "anna", "anna", "Anna")
        CredentialStore(app, Endpoints.Live).saveIdentity("test-token", "anna")
        app.graph.lastVisits.save(LastVisit(anna, den, listOf(den), SidebarPins.Empty), token = "test-token")
        app.graph.answers.keep("anna", "den", "/library/sections", """{"MediaContainer":{"Directory":[{"key":"1","type":"movie","title":"Movies"}]}}""", secret = "test-token")
        AppPreferences(app, Endpoints.Live).liveTv = setOf(LiveTvServer("anna", "den"))
        val model = start()
        fun waitFor(what: String, isSo: () -> Boolean) {
            val end = System.nanoTime() + 5_000_000_000
            while (!isSo() && System.nanoTime() < end) {
                shadowOf(Looper.getMainLooper()).idle()
                Thread.sleep(5)
            }
            assertTrue(what, isSo())
        }
        fun hasPlace() = model.hasLiveTv.value && ServerShelf.libraries(model.shelves.value).any { it.kind == MediaKind.LiveTv }
        assertTrue("before anything is read", model.hasLiveTv.value)
        waitFor("Home opens on what was kept, was ${model.phase.value}") { model.phase.value is Phase.Ready }
        assertTrue("with the place of Live TV", hasPlace())

        // Nothing answers on this network.
        var guide: Result<LiveTv?>? = null
        model.viewModelScope.launch { guide = Result.success(model.liveTv(den)) }
        waitFor("the guide was given up") { guide != null }
        assertNull(guide?.getOrNull())
        assertTrue("still there", hasPlace())
        assertEquals("and on the next start", setOf(LiveTvServer("anna", "den")), app.graph.preferences.liveTv)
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
    fun aCategoryOpenedFromSearchLeadsBackToItAndLeavesTheLibraryTabAlone() {
        val model = start { saveIdentity("test-token") }
        val nav = Navigator(model).apply { openSearch() }
        val den = VerifiedServer("Den", "den", "http://127.0.0.1:1", "t", local = true, relay = false)
        val page = Page.Category(LibrarySource.OnServer(den, Section("1", "movie", "Movies"), MediaKind.Movies), LibraryCategory("/library/sections/1/all?genre=6", "Comedy"))
        nav.push(page)
        assertEquals(page, nav.page)
        nav.wantsToType = false
        nav.back()
        assertEquals(Page.Search, nav.page)
        assertEquals("the keyboard stays down", false, nav.wantsToType)
        assertEquals(null, nav.library)
        model.viewModelScope.cancel()
    }

    @Test
    fun whatWasOpenedWhileWaitingStaysOpenOnceTheServerAnswers() {
        val model = start { saveIdentity("test-token") }
        val waiting = Navigator(model)
        waiting.select(Destination.Downloads)
        waiting.openSearch()
        waiting.words.setTextAndPlaceCursorAtEnd("silo")
        waiting.drawer = Drawer.Playback
        val nav = Navigator(model, Destination.Library)
        nav.takeOver(waiting)
        assertEquals(Triple(Destination.Downloads, Page.Search, "silo"), Triple(nav.destination, nav.page, nav.words.text.toString()))
        assertEquals(Drawer.Playback, nav.drawer)
        assertEquals("the next wait begins on Home", Triple(Destination.Home, null, ""), Triple(waiting.destination, waiting.page, waiting.words.text.toString()))
        nav.takeOver(waiting)
        assertEquals("nothing was opened this time", Destination.Downloads, nav.destination)
        model.viewModelScope.cancel()
    }

    @Test
    fun aWayThatIsNotOnTheBarLeadsBackToWhereItBegan() {
        val model = start { saveIdentity("test-token") }
        val nav = Navigator(model)
        nav.select(Destination.Library)
        nav.push(Page.Watchlist)
        assertNull("the Watchlist belongs to no place", nav.place)
        nav.openDownloads()
        assertEquals(Triple(Destination.Downloads, Destination.Downloads, null), Triple(nav.destination, nav.place, nav.page))
        nav.back()
        assertEquals(Destination.Library to Page.Watchlist, nav.destination to nav.page)
        nav.back()
        assertEquals(Destination.Library to null, nav.destination to nav.page)
        nav.back()
        assertEquals(Destination.Home, nav.destination)
        assertFalse(nav.canGoBack)

        nav.openDownloads()
        nav.select(Destination.Library)
        nav.back()
        assertEquals("the bar starts over", Destination.Home, nav.destination)
        model.viewModelScope.cancel()
    }

    @Test
    fun searchOpensEmptyAndAsksForTheKeyboardOnce() {
        val model = start { saveIdentity("test-token") }
        val nav = Navigator(model)
        nav.openSearch()
        assertTrue(nav.wantsToType)
        nav.wantsToType = false
        nav.words.setTextAndPlaceCursorAtEnd("silo")
        model.search("silo")
        nav.push(Page.Watchlist)
        nav.back()
        assertEquals("coming back to it keeps the words and no keyboard", "silo" to false, nav.words.text.toString() to nav.wantsToType)
        nav.back()
        nav.openSearch()
        assertEquals("nothing of the last search is left", "" to SearchState.Idle, nav.words.text.toString() to model.search.value)
        model.viewModelScope.cancel()
    }

    @Test
    fun liveTvIsOnTheBarFromTheStartForAProfileThatHadIt() {
        AppPreferences(app, Endpoints.Live).liveTv = setOf(LiveTvServer("robin", "den"))
        val model = start { saveIdentity("test-token", "robin") }
        assertTrue("before any server answered", model.hasLiveTv.value)
        model.viewModelScope.cancel()
        val later = start { saveIdentity("test-token", "sam") }
        assertFalse("another profile has none", later.hasLiveTv.value)
        later.viewModelScope.cancel()
    }

    @Test
    fun aServerWithoutLiveTvAnyMoreIsForgottenAndOneThatIsSilentIsNot() {
        fun shelf(id: String, libraries: Remote<List<LibrarySource.OnServer>>) = ServerShelf(id, id, libraries)
        fun live(id: String) = Remote.Loaded(LibrarySource.of(VerifiedServer(id, id, "https://$id", "t", local = true, relay = false), emptyList(), hasLiveTv = true))
        val known = setOf(LiveTvServer("robin", "den"), LiveTvServer("sam", "den"))
        assertEquals("silent", known, LiveTvServer.after(known, "robin", listOf(shelf("den", Remote.Loading))))
        assertEquals(setOf(LiveTvServer("sam", "den")), LiveTvServer.after(known, "robin", listOf(shelf("den", Remote.Loaded(emptyList())))))
        assertEquals(setOf(LiveTvServer("sam", "den"), LiveTvServer("robin", "cabin")), LiveTvServer.after(known, "robin", listOf(shelf("cabin", live("cabin")))))
    }

    @Test
    fun aWatchlistTitleKeepsThePictureItWasFirstDrawnWith() {
        val model = start { saveIdentity("test-token") }
        val owned = MediaItem("7", "/library/metadata/7", "movie", "Ronin", thumb = "/library/metadata/7/thumb/1")
        val late = WatchlistItem("a", "movie", "Ronin", thumb = "https://pictures.example/a.jpg")
        val known = late.copy(ratingKey = "b")
        assertEquals(late.thumb, model.watchlistPicture(late, owned = null))
        assertEquals("found in a library afterwards", late.thumb, model.watchlistPicture(late, owned))
        assertEquals("known from the first frame", owned.thumb, model.watchlistPicture(known, owned))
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
