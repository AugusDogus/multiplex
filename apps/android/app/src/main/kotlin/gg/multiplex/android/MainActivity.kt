package gg.multiplex.android

import android.Manifest
import android.app.PictureInPictureParams
import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.content.pm.ActivityInfo
import android.content.pm.PackageManager
import android.content.res.Configuration
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.SystemClock
import android.provider.Settings
import android.view.View
import android.view.ViewTreeObserver
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.compose.runtime.Composable
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import gg.multiplex.android.ui.MultiplexApp
import gg.multiplex.android.ui.isStartSlow
import gg.multiplex.android.ui.theme.MultiplexTheme
import gg.multiplex.android.ui.tv.TvApp
import gg.multiplex.android.ui.tv.TvTheme
import gg.multiplex.android.ui.tv.isTelevision
import kotlinx.coroutines.launch

class MainActivity : ComponentActivity() {
    private val viewModel: AppViewModel by viewModels()

    /** The answer comes once the app is in front again. A browser without Custom Tabs may still have the page open then. */
    private val signInPage = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) {
        if (SignInPage.browser(this) != null) viewModel.signInPageClosed()
    }

    /** Downloads run whatever the answer is. */
    private val noticePermission = registerForActivityResult(ActivityResultContracts.RequestPermission()) { viewModel.askedForNotices() }

    private val localNetworkRequest = registerForActivityResult(ActivityResultContracts.RequestPermission()) { granted -> viewModel.setHomeBlocked(!granted) }

    /** What Android said about a reason to ask, before the viewer's own request. */
    private var couldExplain = false

    /** The same request, made by the viewer. */
    private val homeRequest = registerForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
        viewModel.setHomeBlocked(!granted)
        if (LocalNetwork.needsSettings(granted, couldExplain, shouldShowRequestPermissionRationale(LOCAL_NETWORK))) openAppSettings()
    }

    internal var inPictureInPicture by mutableStateOf(false)
        private set
    internal val supportsPip by lazy { packageManager.hasSystemFeature(PackageManager.FEATURE_PICTURE_IN_PICTURE) }

    /** The window that leaving the app opens; null while no video is playing on screen. */
    private var pipOnLeave: PictureInPictureParams? = null

    override fun onPictureInPictureModeChanged(isInPictureInPictureMode: Boolean, newConfig: Configuration) {
        super.onPictureInPictureModeChanged(isInPictureInPictureMode, newConfig)
        inPictureInPicture = isInPictureInPictureMode
        // Closing the window stops a video: nobody is watching it. In a room only this device pauses.
        if (!isInPictureInPictureMode && PictureInPicture.closedOnVideo(lifecycle.currentState, viewModel.engine.status.value)) viewModel.leaveVideo()
    }

    override fun onStart() {
        super.onStart()
        viewModel.returnToVideo()
    }

    /** Android 12 and later enter by themselves, from [pipParams]. */
    override fun onUserLeaveHint() {
        super.onUserLeaveHint()
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S && !isInPictureInPictureMode) pipOnLeave?.let { enterPictureInPictureMode(it) }
    }

    /** Dark mode switches in place: Compose re-reads the theme, and the system bar icons are restyled here. */
    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        enableEdgeToEdge()
    }

    private fun pipParams(playing: Boolean, ratio: Float?) = PictureInPictureParams.Builder().apply {
        setAspectRatio(PictureInPicture.aspect(ratio))
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) setAutoEnterEnabled(playing)
    }.build()

    internal fun updatePip(playing: Boolean, ratio: Float?) {
        if (!supportsPip) return
        val params = pipParams(playing, ratio)
        pipOnLeave = params.takeIf { playing }
        setPictureInPictureParams(params)
    }

    internal fun enterPip(playing: Boolean, ratio: Float?) {
        if (supportsPip && !isInPictureInPictureMode && !enterPictureInPictureMode(pipParams(playing, ratio))) {
            viewModel.notify("Picture-in-picture is unavailable. Check the app's picture-in-picture permission.")
        }
    }

    internal fun fullscreen(enabled: Boolean) {
        val controller = WindowCompat.getInsetsController(window, window.decorView)
        if (enabled) {
            controller.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            controller.hide(WindowInsetsCompat.Type.systemBars())
        } else {
            controller.show(WindowInsetsCompat.Type.systemBars())
            controller.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_DEFAULT
        }
    }

    /** Phones hold video sideways, as every video app does; tablets keep the way they are held. */
    internal fun landscape(enabled: Boolean) {
        val phone = resources.configuration.smallestScreenWidthDp < TABLET_WIDTH_DP
        requestedOrientation = if (enabled && phone) ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE else ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        enableEdgeToEdge()
        super.onCreate(savedInstanceState)
        inPictureInPicture = isInPictureInPictureMode
        // A recreated activity replays its launch intent; the token and room link were already consumed then.
        if (savedInstanceState == null) handle(intent)
        lifecycleScope.launch {
            viewModel.signInPages.collect { page ->
                when (page) {
                    is SignInPage.Open -> try {
                        signInPage.launch(page.intent(this@MainActivity))
                    } catch (_: ActivityNotFoundException) {
                        viewModel.notify(NO_BROWSER)
                        viewModel.signInPageClosed()
                    }
                    SignInPage.Close -> if (!lifecycle.currentState.isAtLeast(Lifecycle.State.RESUMED)) SignInPage.close(this@MainActivity)
                }
            }
        }
        askForLocalNetwork()
        val television = isTelevision(this)
        // A television shows no notices.
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU && !television) {
            lifecycleScope.launch { viewModel.noticeRequests.collect { noticePermission.launch(Manifest.permission.POST_NOTIFICATIONS) } }
        }
        setContent {
            NoteOpened()
            if (television) TvTheme { TvApp(viewModel) } else MultiplexTheme { MultiplexApp(viewModel) }
        }
        holdLaunchScreen()
    }

    /** Whether there is something to show by now. */
    private var isOpened = false

    @Composable
    private fun NoteOpened() {
        val phase by viewModel.phase.collectAsStateWithLifecycle()
        // A start that takes long shows its skeleton.
        val isSlow = isStartSlow()
        SideEffect { isOpened = isOpened || phase != Phase.Starting || isSlow }
    }

    /** Android's launch screen stays until what was here last time can take its place, with its pictures. */
    private fun holdLaunchScreen() {
        val pictures = (application as MultiplexApplication).picturesOnTheWay
        val content = findViewById<View>(android.R.id.content)
        content.viewTreeObserver.addOnPreDrawListener(object : ViewTreeObserver.OnPreDrawListener {
            /** When it was first laid out. Only then are the bars over it measured, and its pictures asked for from another thread. */
            private var laidOutAt: Long? = null
            private var passes = 0

            override fun onPreDraw(): Boolean {
                if (!isOpened) return false
                val now = SystemClock.uptimeMillis()
                val waited = now - (laidOutAt ?: now.also { laidOutAt = it })
                if (++passes <= PASSES || !pictures.isNone && waited < PICTURES_MS) return false
                content.viewTreeObserver.removeOnPreDrawListener(this)
                return true
            }
        })
    }

    private fun askForLocalNetwork() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.CINNAMON_BUN) return
        lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) {
                viewModel.phase.collect { phase ->
                    val granted = checkSelfPermission(LOCAL_NETWORK) == PackageManager.PERMISSION_GRANTED
                    viewModel.setHomeBlocked(!granted)
                    if (LocalNetwork.shouldAsk(Build.VERSION.SDK_INT, granted, viewModel.localNetworkAsked, phase)) {
                        viewModel.localNetworkAsked = true
                        localNetworkRequest.launch(LOCAL_NETWORK)
                    }
                }
            }
        }
        lifecycleScope.launch {
            viewModel.homeRequests.collect {
                couldExplain = shouldShowRequestPermissionRationale(LOCAL_NETWORK)
                homeRequest.launch(LOCAL_NETWORK)
            }
        }
    }

    private fun openAppSettings() {
        try {
            startActivity(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", packageName, null)))
            // Android files it under a name that says nothing of a network.
            Toast.makeText(this, "Open Permissions and allow Nearby devices", Toast.LENGTH_LONG).show()
        } catch (_: ActivityNotFoundException) {
            viewModel.notify("Android does not ask again. Open Multiplex under Apps in this device's settings, and allow Nearby devices under Permissions.")
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        handle(intent)
    }

    private fun handle(intent: Intent?) {
        if (intent?.action == OPEN_DOWNLOADS) viewModel.askForDownloads()
        consumeDebugToken(intent)
        consumeLink(intent)
    }

    /** A shared title opens, and a room is joined, after sign-in if needed. */
    private fun consumeLink(intent: Intent?) {
        if (intent?.action != Intent.ACTION_VIEW) return
        val link = intent.dataString
        // Consumed once, so rotating or returning to the activity never opens it again.
        intent.data = null
        val title = TitleLink.parse(link)
        val roomId = RoomDeepLink.parse(link)
        when {
            title != null -> viewModel.openTitleLink(title)
            roomId != null -> viewModel.openRoomDeepLink(roomId)
            link != null -> viewModel.notify("Multiplex could not read that link, so nothing was opened. Ask for it to be sent again.")
        }
    }

    /**
     * Debug builds only: `adb shell am start -n gg.multiplex.android/.MainActivity --es mpx_debug_token <token>`
     * signs straight in without the PIN flow. The extra is removed after use and never logged.
     * `BuildConfig.DEBUG` is a compile-time constant, so release builds drop this path entirely.
     */
    private fun consumeDebugToken(intent: Intent?) {
        if (!BuildConfig.DEBUG || intent == null) return
        val token = intent.getStringExtra(DEBUG_TOKEN_EXTRA)?.trim()
        intent.removeExtra(DEBUG_TOKEN_EXTRA)
        if (!token.isNullOrEmpty()) viewModel.signInWithToken(token)
    }

    internal companion object {
        private const val DEBUG_TOKEN_EXTRA = "mpx_debug_token"
        private const val LOCAL_NETWORK = Manifest.permission.ACCESS_LOCAL_NETWORK
        private const val OPEN_DOWNLOADS = "gg.multiplex.android.OPEN_DOWNLOADS"

        /** How long a start waits for what was kept before it shows a skeleton. */
        const val LAUNCH_MS = 1_000L

        /** The longest Android's launch screen waits for pictures. One this device does not have fails at once. */
        private const val PICTURES_MS = 1_000L
        private const val PASSES = 2

        /** Android's own line between phones and tablets. */
        private const val TABLET_WIDTH_DP = 600

        fun openDownloads(context: Context): Intent =
            Intent(context, MainActivity::class.java).setAction(OPEN_DOWNLOADS).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_SINGLE_TOP)
    }
}
