package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.ui.unit.dp

/**
 * Space the floating chrome covers on the current screen: the top bar (server, search, profile)
 * or a page's back button, and the bottom navigation bar plus mini-player, including system
 * insets. Scrolling screens pad their content by it so headings and captions never sit under
 * the Haze glass.
 */
val LocalChromePadding = compositionLocalOf { PaddingValues() }

/** What a page that scrolls has to spare at its end for a notice that lies over it. Only that end moves for it, so nothing in sight does. */
val LocalNoticeRoom = compositionLocalOf { 0.dp }
