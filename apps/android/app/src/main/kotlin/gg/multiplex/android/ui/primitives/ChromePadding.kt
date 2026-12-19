package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.runtime.compositionLocalOf

/**
 * Space the floating chrome covers on the current screen: the top bar (server, search, profile)
 * or a page's back button, and the bottom navigation bar plus mini-player, including system
 * insets. Scrolling screens pad their content by it so headings and captions never sit under
 * the Haze glass.
 */
val LocalChromePadding = compositionLocalOf { PaddingValues() }
