package gg.multiplex.android

import gg.multiplex.core.auth.Pin
import gg.multiplex.core.auth.PinStatus
import gg.multiplex.core.auth.PlexAuth
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.map
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlin.reflect.KMutableProperty0

/**
 * Signing in on Plex's own page, for phones and tablets. A PIN is ready before the button is
 * pressed, so the page opens at once. Plex's page cannot open the app, so polling finds out when
 * the PIN is linked. [saved] keeps the PIN while the page is open: Android may stop the app
 * meanwhile.
 */
class BrowserSignIn(
    private val auth: PlexAuth,
    private val saved: KMutableProperty0<Pin?>,
    private val scope: CoroutineScope,
    private val onStep: (SignInStep) -> Unit,
    private val onOpen: (page: String) -> Unit,
    private val onEnd: (PlexResult<String>) -> Unit,
    private val pollMs: Long = POLL_MS,
    private val clock: () -> Long = System::currentTimeMillis,
) {
    private data class Prepared(val pin: Pin, val atMs: Long)

    private var prepared: Prepared? = null

    /** The prepared PIN whose page is open. */
    private var opened: Prepared? = null
    private var isClosed = false

    /** Set when the person came back from the page, until Plex said whether they signed in on it. */
    private var isBack = false

    /** One PIN is asked for at a time: a press while one is on its way waits for that one. */
    private val asking = Mutex()
    private var preparing: Job? = null
    private var waiting: Job? = null
    private val checks = Channel<Unit>(Channel.CONFLATED)

    /** Has a PIN ready while the sign-in button shows, and replaces it before it grows old. */
    fun prepare() {
        if (preparing?.isActive == true) return
        preparing = scope.launch {
            while (true) {
                // The button asks again and says what is wrong if this fails.
                freshPin()
                delay(prepared?.let { it.atMs + FRESH_MS - clock() } ?: RETRY_MS)
            }
        }
    }

    fun start() {
        // Back from the page without having signed in: the same page opens again.
        saved.get()?.takeIf { isWaiting }?.let(auth::signInPage)?.let { page ->
            isBack = false
            onStep(SignInStep.Browser(page))
            return onOpen(page)
        }
        waiting?.cancel()
        val pin = prepared?.takeIf(::isFresh)?.pin
        if (pin != null) return open(pin)
        onStep(SignInStep.Requesting)
        waiting = scope.launch {
            when (val asked = freshPin()) {
                is PlexResult.Err -> onEnd(asked)
                is PlexResult.Ok -> open(asked.value)
            }
        }
    }

    /** Goes on with a sign-in whose page was open when the app was stopped. False if there is none. */
    fun resume(): Boolean {
        val pin = saved.get() ?: return false
        if (pin.status(clock()) is PinStatus.Expired) {
            saved.set(null)
            return false
        }
        return wait(pin, isBack = true) != null
    }

    /**
     * The person is back: ask Plex now. If they have not signed in they can open the page again, and
     * it is still waited for, since the page may be open in a browser of its own. Nothing happens
     * unless a sign-in is under way.
     */
    fun checkNow() {
        if (!isWaiting) return
        isBack = true
        checks.trySend(Unit)
    }

    /** The person closed the page. They may have signed in first, so Plex has the last word. */
    fun pageClosed() {
        if (!isWaiting) return
        isClosed = true
        checkNow()
    }

    private val isWaiting get() = saved.get() != null && waiting?.isActive == true

    /** Forgets the sign-in under way and its PIN; an unlinked one just expires. */
    fun stop() {
        waiting?.cancel()
        preparing?.cancel()
        saved.set(null)
    }

    private fun open(pin: Pin) {
        preparing?.cancel()
        opened = prepared
        prepared = null
        saved.set(pin)
        wait(pin)?.let(onOpen)
    }

    /** The page [pin] is linked on, once waiting for that has started. */
    private fun wait(pin: Pin, isBack: Boolean = false): String? {
        val page = auth.signInPage(pin) ?: return null
        isClosed = false
        this.isBack = isBack
        onStep(SignInStep.Browser(page))
        waiting = scope.launch {
            val token = auth.waitForStrongToken(pin, pollMs, checks, isBack = ::isBack) {
                if (!isClosed) {
                    this@BrowserSignIn.isBack = false
                    onStep(SignInStep.Browser(page, isOpen = false))
                }
                isClosed
            }
            if (token != null) {
                onEnd(token)
            } else {
                // The same page opens at once if they change their mind.
                prepared = opened
                onStep(SignInStep.Idle)
                prepare()
            }
            opened = null
            saved.set(null)
        }
        return page
    }

    private suspend fun freshPin(): PlexResult<Pin> = asking.withLock {
        prepared?.takeIf(::isFresh)?.let { return PlexResult.ok(it.pin) }
        prepared = null
        auth.createStrongPin().map { pin -> pin.also { prepared = Prepared(it, clock()) } }
    }

    private fun isFresh(made: Prepared) = clock() - made.atMs < FRESH_MS

    companion object {
        /** A PIN lives for half an hour; one this young leaves plenty of that to sign in. */
        const val FRESH_MS = 5 * 60_000L
        const val RETRY_MS = 30_000L
        const val POLL_MS = 2_000L
    }
}
