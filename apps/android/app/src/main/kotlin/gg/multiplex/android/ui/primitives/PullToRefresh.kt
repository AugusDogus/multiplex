package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.pulltorefresh.PullToRefreshBox
import androidx.compose.material3.pulltorefresh.PullToRefreshDefaults
import androidx.compose.material3.pulltorefresh.rememberPullToRefreshState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.Dp
import gg.multiplex.android.ui.theme.Multiplex
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/** An answer can be here before the spinner has come to rest, which then would jump away. */
private const val LEAST_MS = 500L

/** [content] that is read again with [onRefresh] when it is pulled down. It stays on screen meanwhile, under a spinner [top] from the edge. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun PullToRefresh(top: Dp, onRefresh: suspend () -> Unit, content: @Composable () -> Unit) {
    val state = rememberPullToRefreshState()
    val scope = rememberCoroutineScope()
    var isRefreshing by remember { mutableStateOf(false) }
    PullToRefreshBox(
        isRefreshing,
        onRefresh = {
            scope.launch {
                isRefreshing = true
                try {
                    val least = launch { delay(LEAST_MS) }
                    onRefresh()
                    least.join()
                } finally {
                    isRefreshing = false
                }
            }
        },
        Modifier.fillMaxSize(),
        state,
        indicator = {
            PullToRefreshDefaults.Indicator(
                state,
                isRefreshing,
                Modifier.align(Alignment.TopCenter).padding(top = top).semantics {
                    if (isRefreshing) {
                        contentDescription = "Refreshing"
                        liveRegion = LiveRegionMode.Polite
                    }
                },
                containerColor = Multiplex.palette.surface3,
                color = Multiplex.palette.textPrimary,
            )
        },
    ) { content() }
}
