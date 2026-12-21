package gg.multiplex.android.ui.screens

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Search
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LoadingIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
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
import androidx.compose.ui.text.input.ImeAction
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.SearchState
import gg.multiplex.android.ui.primitives.MultiplexShelf
import gg.multiplex.android.ui.primitives.MultiplexTile
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.MediaItem
import gg.multiplex.tokens.MultiplexAspect
import gg.multiplex.tokens.MultiplexTokens

/** Tile shape for a search hit of any Plex type. */
fun aspectForType(type: String): MultiplexAspect = when (type) {
    "episode", "clip" -> MultiplexTokens.Primitive.TileStill
    "artist", "album", "track" -> MultiplexTokens.Primitive.TileAlbum
    "photo" -> MultiplexTokens.Primitive.TilePhoto
    else -> MultiplexTokens.Primitive.TilePoster
}

/**
 * Global search over the current server: one shelf per Plex hub (Movies, Shows, Episodes,
 * Artists, Albums, Tracks, Photos...). Tracks play, photos open the lightbox, everything else
 * opens its details or show screen.
 */
@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
fun SearchScreen(viewModel: AppViewModel, onClose: () -> Unit, onOpen: (MediaItem) -> Unit) {
    val close = {
        viewModel.clearSearch()
        onClose()
    }
    BackHandler(onBack = close)
    var query by rememberSaveable { mutableStateOf("") }
    val state by viewModel.search.collectAsStateWithLifecycle()
    val focus = remember { FocusRequester() }
    val keyboard = LocalSoftwareKeyboardController.current
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    LaunchedEffect(Unit) { focus.requestFocus() }

    // The bottom is left to the results' padding, which clears the phone's floating capsule.
    Column(
        Modifier
            .fillMaxSize()
            .background(palette.canvas)
            .windowInsetsPadding(WindowInsets.safeDrawing.only(WindowInsetsSides.Top + WindowInsetsSides.Horizontal))
            .imePadding(),
    ) {
        Row(Modifier.fillMaxWidth().padding(spacing.half), verticalAlignment = Alignment.CenterVertically) {
            IconButton(onClick = close) { Icon(Icons.AutoMirrored.Filled.ArrowBack, "Close search", tint = palette.textPrimary) }
            OutlinedTextField(
                value = query,
                onValueChange = {
                    query = it
                    viewModel.search(it)
                },
                singleLine = true,
                placeholder = { Text("Movies, shows, episodes, music, photos") },
                leadingIcon = { Icon(Icons.Default.Search, null) },
                trailingIcon = {
                    if (query.isNotEmpty()) {
                        IconButton(onClick = {
                            query = ""
                            viewModel.clearSearch()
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
                modifier = Modifier.weight(1f).focusRequester(focus),
            )
        }
        when (val s = state) {
            SearchState.Idle -> Hint("Search every library on this server.")
            is SearchState.Searching -> Box(Modifier.fillMaxWidth().padding(spacing.gutter), contentAlignment = Alignment.Center) { LoadingIndicator() }
            is SearchState.Failed -> Column(Modifier.padding(spacing.gutter), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
                Text(s.error.message, style = MaterialTheme.typography.bodyMedium, color = palette.textPrimary)
                OutlinedButton(onClick = { viewModel.search(s.query) }) { Text("Retry") }
            }
            is SearchState.Results -> if (s.hubs.isEmpty()) {
                Hint("Nothing matches \"${s.query}\".")
            } else {
                LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(top = spacing.half, bottom = bottomClearance()), verticalArrangement = Arrangement.spacedBy(spacing.gutter)) {
                    items(s.hubs, key = { it.hubIdentifier ?: it.title }) { hub ->
                        MultiplexShelf(hub.title, hub.items, key = { it.ratingKey }) { item ->
                            val aspect = aspectForType(item.type)
                            MultiplexTile(
                                title = item.title,
                                imagePath = item.thumb ?: item.grandparentThumb,
                                aspect = aspect,
                                width = posterWidth(aspect),
                                subtitle = episodeNumber(item)?.let { number -> listOfNotNull(item.grandparentTitle, number).joinToString(" · ") }
                                    ?: item.parentTitle ?: item.year?.toString(),
                                progress = item.progress,
                                onClick = {
                                    when {
                                        item.type == "track" || item.type == "photo" -> viewModel.open(item, hub.items)
                                        else -> onOpen(item)
                                    }
                                },
                            )
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun Hint(message: String) {
    Text(
        message,
        style = MaterialTheme.typography.bodyMedium,
        color = Multiplex.palette.textSecondary,
        modifier = Modifier.padding(horizontal = Multiplex.spacing.gutter, vertical = Multiplex.spacing.half),
    )
}
