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
        // A recreated activity replays its launch intent; the token was already consumed then.
        if (savedInstanceState == null) consumeDebugToken(intent)
        setContent {
            MultiplexTheme { MultiplexApp(viewModel) }
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        consumeDebugToken(intent)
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
