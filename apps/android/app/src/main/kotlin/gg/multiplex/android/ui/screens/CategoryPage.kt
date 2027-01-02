package gg.multiplex.android.ui.screens

import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.ui.Page
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.PullToRefresh

/** Every title of a category, to sort. The library itself stays as it was left. */
@Composable
internal fun CategoryPage(page: Page.Category, viewModel: AppViewModel) {
    val browser = remember(page.key) { viewModel.catalog.category(page.source, page.category) }
    LaunchedEffect(browser) { browser.reload() }
    PullToRefresh(LocalChromePadding.current.calculateTopPadding(), browser::refreshTab) {
        TitleGrid(browser, viewModel, empty = "Nothing in ${page.category.title} any more.") { LibraryControls(browser, it, sortOnly = true) }
    }
}
