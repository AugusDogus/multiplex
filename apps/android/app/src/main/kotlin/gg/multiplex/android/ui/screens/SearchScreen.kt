package gg.multiplex.android.ui.screens

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Search
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LoadingIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.SearchState
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.ServerScope
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.SearchHit
import gg.multiplex.tokens.MultiplexAspect
import gg.multiplex.tokens.MultiplexTokens

/** Tile shape for any Plex type. */
fun aspectForType(type: String): MultiplexAspect = when (type) {
    "episode", "clip" -> MultiplexTokens.Primitive.TileStill
    "artist", "album", "track" -> MultiplexTokens.Primitive.TileAlbum
    "photo", "photoalbum" -> MultiplexTokens.Primitive.TilePhoto
    else -> MultiplexTokens.Primitive.TilePoster
}

private val HitArt = 40.dp
private val HitHeight = 64.dp
private const val SERVER_FRACTION = 0.3f

/** Search across every connected server. Each result says what it is and which server has it. */
@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
internal fun SearchScreen(viewModel: AppViewModel) {
    val nav = LocalNavigator.current
    var query by rememberSaveable { mutableStateOf("") }
    val state by viewModel.search.collectAsStateWithLifecycle()
    val focus = remember { FocusRequester() }
    val keyboard = LocalSoftwareKeyboardController.current
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    // Coming back to results from one of them keeps the keyboard away.
    LaunchedEffect(Unit) { if (query.isEmpty()) focus.requestFocus() }

    Column(Modifier.fillMaxSize().statusBarsPadding().imePadding()) {
        OutlinedTextField(
            value = query,
            onValueChange = {
                query = it
                viewModel.search(it)
            },
            singleLine = true,
            shape = CircleShape,
            placeholder = { Text("Search every server", maxLines = 1) },
            leadingIcon = { Icon(Icons.Default.Search, null) },
            trailingIcon = {
                if (query.isNotEmpty()) {
                    IconButton(onClick = {
                        query = ""
                        viewModel.clearSearch()
                        focus.requestFocus()
                    }) { Icon(Icons.Default.Close, "Clear search") }
                }
            },
            keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
            keyboardActions = KeyboardActions(onSearch = { keyboard?.hide() }),
            colors = OutlinedTextFieldDefaults.colors(
                focusedBorderColor = palette.accent,
                unfocusedBorderColor = palette.surface4,
                cursorColor = palette.accent,
                focusedTextColor = palette.textPrimary,
                unfocusedTextColor = palette.textPrimary,
            ),
            modifier = Modifier.fillMaxWidth().padding(horizontal = spacing.gutter, vertical = spacing.half).focusRequester(focus),
        )
        when (val s = state) {
            SearchState.Idle -> Gutters { InlineMessage("Find movies, shows, episodes, music and more on every server you can reach.") }
            is SearchState.Searching -> Box(Modifier.fillMaxWidth().padding(spacing.gutter), contentAlignment = Alignment.Center) {
                LoadingIndicator(Modifier.semantics { contentDescription = "Searching" })
            }
            is SearchState.Failed -> Gutters { InlineMessage(s.error, onRetry = { viewModel.search(s.query) }) }
            is SearchState.Results -> LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = bottomClearance())) {
                if (s.results.groups.isEmpty()) item(key = "none") { Gutters { InlineMessage("No results for “${s.query}”") } }
                s.results.groups.forEach { group ->
                    item(key = group.title) {
                        Text(
                            group.title,
                            style = MaterialTheme.typography.titleSmall,
                            color = palette.textSecondary,
                            modifier = Modifier.padding(start = spacing.gutter, end = spacing.gutter, top = spacing.half, bottom = spacing.quarter).semantics { heading() },
                        )
                    }
                    items(group.hits, key = { "${it.server.machineIdentifier}/${it.item.ratingKey}" }) { hit ->
                        ServerScope(viewModel, hit.server) {
                            Hit(hit) {
                                keyboard?.hide()
                                nav.open(hit.server, hit.item, group.hits.filter { it.server == hit.server }.map { it.item })
                            }
                        }
                    }
                }
                s.results.failures.firstOrNull()?.let { failure ->
                    item(key = "failures") { Box(Modifier.padding(top = spacing.half)) { Gutters { InlineMessage("Some servers did not answer. ${failure.message}", onRetry = { viewModel.search(s.query) }, failure.details) } } }
                }
            }
        }
    }
}

@Composable
private fun Hit(hit: SearchHit, onClick: () -> Unit) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Row(
        Modifier.fillMaxWidth().clickable(role = Role.Button, onClick = onClick).heightIn(min = HitHeight).padding(horizontal = spacing.gutter, vertical = spacing.quarter),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(spacing.half + spacing.quarter),
    ) {
        Box(Modifier.size(HitArt, HitHeight), contentAlignment = Alignment.Center) { Poster(hit.item, HitArt) }
        Column(Modifier.weight(1f)) {
            Text(hit.item.title, style = MaterialTheme.typography.labelLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            Text(MediaFacts.searchLine(hit.item), style = MaterialTheme.typography.bodySmall, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
        Text(
            hit.server.name,
            style = MaterialTheme.typography.bodySmall,
            color = palette.textSecondary,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.widthIn(max = Multiplex.viewport.width * SERVER_FRACTION),
        )
    }
}
