package gg.multiplex.android.ui.tv

import android.app.Activity
import android.content.Intent
import android.speech.RecognizerIntent
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.text.input.rememberTextFieldState
import androidx.compose.foundation.text.input.setTextAndPlaceCursorAtEnd
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Mic
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.unit.Dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.SearchState
import gg.multiplex.android.ui.isSaid
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.SearchResults
import kotlinx.coroutines.flow.drop

private const val ENTRY = "entry"
private const val RESULTS = 1

/** What search found as shelves: each kind on its own, then people. A result names its server when there are [several]. */
internal fun searchShelves(results: SearchResults, several: Boolean): List<TvShelf> {
    val hits = results.groups.flatMap { it.hits }
    fun shelf(title: String, vararg types: String): TvShelf {
        val found = hits.filter { it.item.type in types }
        return TvShelf(
            "found:$title",
            title,
            found.map { hit ->
                TvCardModel.Title(
                    hit.server,
                    hit.item,
                    if (hit.item.type == "episode") CardShape.Still else CardShape.of(hit.item.type),
                    siblings = found.filter { it.server == hit.server }.map { it.item },
                    captions = MediaFacts.cardLines(hit.item) + listOfNotNull(hit.server.name.takeIf { several }),
                    key = "${hit.server.machineIdentifier}/${hit.item.ratingKey}",
                )
            },
            captioned = true,
        )
    }
    val people = results.people.map { TvCardModel.Person(it.server, it.name, (it.libraries + listOfNotNull(it.server.name.takeIf { _ -> several })).joinToString(" · "), it.thumb, page = it.id?.let { id -> TvPage.Person(it.server, id, it.name) } ?: TvPage.Grid(it.server, it.name, it.path), key = "${it.server.machineIdentifier}/${it.path}") }
    return listOf(
        shelf("Movies", "movie"),
        shelf("TV Shows", "show", "season"),
        shelf("Episodes", "episode"),
        shelf("Music", "artist", "album", "track"),
        TvShelf("found:People", "People", people, captioned = true),
        shelf("Collections", "collection"),
        shelf("Photos", "photo", "photoalbum"),
    ).filter { it.cards.isNotEmpty() }
}

private const val SKELETON_RESULTS = 3

/** Entry on the left with the system keyboard and voice, results on the right as they come. */
@Composable
internal fun TvSearchPage(home: Home, viewModel: AppViewModel, nav: TvNavigator, active: Boolean) {
    val focus = nav.focus(TvPage.Search)
    val field = rememberTextFieldState()
    val state by viewModel.search.collectAsStateWithLifecycle()
    val type = MaterialTheme.typography
    val palette = Multiplex.palette
    val context = LocalContext.current
    val listen = remember { Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH).putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_WEB_SEARCH) }
    val canListen = remember { listen.resolveActivity(context.packageManager) != null }
    // Coming back to results leaves them as they were; only a changed query searches again.
    LaunchedEffect(field) { snapshotFlow { field.text.toString() }.drop(1).collect(viewModel::search) }
    val voice = rememberLauncherForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
        if (result.resultCode == Activity.RESULT_OK) result.data?.getStringArrayListExtra(RecognizerIntent.EXTRA_RESULTS)?.firstOrNull()?.let(field::setTextAndPlaceCursorAtEnd)
    }
    val found = (state as? SearchState.Results)?.results
    val shelves = remember(found, home.servers.size) { found?.let { searchShelves(it, several = home.servers.size > 1) }.orEmpty() }
    val rows = listOf(FocusRow(ENTRY, listOf("field"), start = true)) +
        listOfNotNull(FocusRow("voice", listOf("voice")).takeIf { canListen }) +
        (if (state is SearchState.Failed) listOf(FocusRow(MESSAGE, listOf(MESSAGE), column = RESULTS)) else emptyList()) +
        shelves.map { it.row.copy(start = false, column = RESULTS) }
    val entryWidth = Tv.menuWidth
    val resultsInset: Dp = Tv.inset + entryWidth + Tv.gap * 2
    OnStage(lastFocused(focus) { spot -> shelves.firstOrNull { it.key == spot.row }?.cards?.firstOrNull { it.key == spot.item } }?.stage, namesFrom = Tv.px(0))
    TvFocusScope(focus, rows, active, Modifier.fillMaxSize(), onEdge = menuEdge(nav)) {
        TvColumn(shelves.map { it.key }, Modifier.padding(top = Tv.safeY * 2)) {
            shelves.forEach { shelf ->
                item(key = shelf.key) { TvShelfRow(shelf, onOpen = { nav.openCard(it, viewModel) }, onOptions = nav::openOptions, inset = resultsInset) }
            }
        }
        Column(Modifier.padding(start = Tv.inset, top = Tv.safeY * 2).width(entryWidth), Arrangement.spacedBy(Tv.half + Tv.quarter)) {
            Text("Search", Modifier.semantics { heading() }, style = type.headlineLarge, color = palette.textPrimary)
            TvTextField(
                FocusSpot(ENTRY, "field"),
                field,
                "Search",
                // Done with typing: on to what was found.
                onDone = { shelves.firstOrNull()?.let { focus.go(FocusSpot(it.key, it.cards.first().key)) } },
                options = KeyboardOptions(imeAction = ImeAction.Search),
            )
            if (canListen) TvButton(FocusSpot("voice", "voice"), "Speak", { voice.launch(listen) }, icon = Icons.Default.Mic)
        }
        Box(Modifier.fillMaxSize().padding(start = resultsInset, top = Tv.safeY * 2 + Tv.action, end = Tv.safeX)) {
            when (val s = state) {
                SearchState.Idle -> Text("Find movies, shows, episodes, music and people on every server you can reach.", style = type.bodyLarge, color = palette.textSecondary)
                is SearchState.Searching -> if (shelves.isEmpty()) BusySpinner(Modifier.size(Tv.railItem).align(Alignment.TopStart).semantics { contentDescription = "Searching" })
                is SearchState.Failed -> if (isSaid(s.error)) Row(horizontalArrangement = Arrangement.spacedBy(Tv.gap)) {
                    TvSkeletonCard(FocusSpot(MESSAGE, MESSAGE), CardShape.Poster, "Searching")
                    repeat(SKELETON_RESULTS) { TvSkeletonShape(CardShape.Poster) }
                } else Column(verticalArrangement = Arrangement.spacedBy(Tv.gap)) {
                    Text(s.error.message, style = type.bodyLarge, color = palette.textPrimary)
                    TvButton(FocusSpot(MESSAGE, MESSAGE), "Try Again", { viewModel.search(s.query) })
                }
                is SearchState.Results -> if (shelves.isEmpty()) Text("No results for \"${s.query}\"", style = type.bodyLarge, color = palette.textSecondary)
            }
        }
    }
}
