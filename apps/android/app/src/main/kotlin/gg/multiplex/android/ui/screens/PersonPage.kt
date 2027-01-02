package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.grid.LazyGridScope
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Remote
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.Page
import gg.multiplex.android.ui.isSaid
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.primitives.LocalReturns
import gg.multiplex.android.ui.primitives.SkeletonLine
import gg.multiplex.android.ui.primitives.TileSkeleton
import gg.multiplex.android.ui.theme.Multiplex
import kotlinx.coroutines.launch

private val PersonPhoto = 96.dp

/** The address of somebody's photo: Plex gives people absolute ones, and older servers paths of their own. */
@Composable
internal fun personPhoto(thumb: String?, size: Dp): String? =
    if (thumb == null || thumb.startsWith("http")) thumb else with(LocalDensity.current) { LocalImages.current.url(thumb, size.toPx(), size.toPx()) }

/** Said when a server lists nothing for a person it named. */
internal fun nothingWith(server: String, person: String): String = "$server has nothing with $person in it."

/** One member of a cast: their picture, their name, and what they are in on this server. */
@Composable
internal fun PersonPage(page: Page.Person, viewModel: AppViewModel) {
    val nav = LocalNavigator.current
    val found by remember(page.key) { viewModel.catalog.appearances(page.server, page.id) }.collectAsStateWithLifecycle()
    LaunchedEffect(page.key, LocalReturns.current) { viewModel.catalog.loadAppearances(page.server, page.id) }
    val scope = rememberCoroutineScope()
    val width = gridTileWidth()
    val waits = isSaid((found as? Remote.Failed)?.error)
    val tiles = gridSkeletonTiles()
    val skeleton: LazyGridScope.() -> Unit = {
        fullRow("heading") { Box { SkeletonLine(MaterialTheme.typography.titleLarge, Modifier.width(width)) } }
        items(tiles) { TileSkeleton(width) }
    }
    PosterGrid(isWaiting = found !is Remote.Loaded && (found !is Remote.Failed || waits)) {
        fullRow("person") {
            Row(horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.gutter), verticalAlignment = Alignment.CenterVertically) {
                Avatar(page.name, personPhoto(page.thumb, PersonPhoto), PersonPhoto)
                Text(page.name, Modifier.semantics { heading() }, style = MaterialTheme.typography.headlineMedium, color = Multiplex.palette.textPrimary, maxLines = 3, overflow = TextOverflow.Ellipsis)
            }
        }
        when (val titles = found) {
            Remote.Idle, Remote.Loading -> skeleton()
            is Remote.Failed -> if (waits) skeleton() else fullRow("error") { InlineMessage(titles.error, onRetry = { scope.launch { viewModel.catalog.loadAppearances(page.server, page.id) } }) }
            is Remote.Loaded -> {
                if (titles.value.rows.isEmpty()) fullRow("empty") { InlineMessage(nothingWith(page.server.name, page.name)) }
                titles.value.rows.forEach { (title, items) ->
                    fullRow(title) { Text(title, Modifier.semantics { heading() }, style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary) }
                    items(items, key = { it.ratingKey }) { item -> ItemTile(item, viewModel, width = width, onClick = { nav.open(page.server, item) }) }
                }
            }
        }
    }
}
