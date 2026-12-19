package gg.multiplex.android

import android.content.Intent
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.viewModels
import gg.multiplex.android.ui.MultiplexApp
import gg.multiplex.android.ui.theme.MultiplexTheme

class MainActivity : ComponentActivity() {
    private val viewModel: AppViewModel by viewModels()

    override fun onCreate(savedInstanceState: Bundle?) {
        enableEdgeToEdge()
        super.onCreate(savedInstanceState)
        // A recreated activity replays its launch intent; the token and room link were already consumed then.
        if (savedInstanceState == null) handle(intent)
        setContent {
            MultiplexTheme { MultiplexApp(viewModel) }
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        handle(intent)
    }

    private fun handle(intent: Intent?) {
        consumeDebugToken(intent)
        consumeRoomLink(intent)
    }

    /** `multiplex://room/<id>` and `https://multiplex.gg/r/<id>` join the room (after sign-in if needed). */
    private fun consumeRoomLink(intent: Intent?) {
        if (intent?.action != Intent.ACTION_VIEW) return
        val roomId = RoomDeepLink.parse(intent.dataString) ?: return
        // Consumed once, so rotating or returning to the activity never rejoins.
        intent.data = null
        viewModel.openRoomDeepLink(roomId)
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

    private companion object {
        const val DEBUG_TOKEN_EXTRA = "mpx_debug_token"
    }
}
