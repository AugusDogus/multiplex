package gg.multiplex.android

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Appearances
import gg.multiplex.core.media.BrowseFilter
import gg.multiplex.core.media.BrowseType
import gg.multiplex.core.media.Cast
import gg.multiplex.core.media.FilterValue
import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.ItemsPage
import gg.multiplex.core.media.LetterIndex
import gg.multiplex.core.media.LibraryCategory
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.LibraryQuery
import gg.multiplex.core.media.MediaCollection
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Page
import gg.multiplex.core.media.PlayTarget
import gg.multiplex.core.media.Playlist
import gg.multiplex.core.media.Section
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

internal fun <T> PlexResult<T>.toRemote(): Remote<T> = when (this) {
    is PlexResult.Ok -> Remote.Loaded(value)
    is PlexResult.Err -> Remote.Failed(error)
}

/** A listing that loads a page at a time as it is scrolled. */
class PagedItems(private val scope: CoroutineScope, private val fetch: suspend (Page) -> PlexResult<ItemsPage>) {
    /** [missing] are the places in the listing whose titles could not be read, and [next] is where the next page starts. */
    data class State(
        val items: List<MediaItem> = emptyList(),
        val total: Int? = null,
        val loading: Boolean = true,
        val done: Boolean = false,
        val error: PlexError? = null,
        val missing: List<Int> = emptyList(),
        val next: Int = 0,
    ) {
        /** Which of [items] is at [place] in the listing, or the first after it. */
        fun indexAt(place: Int): Int = place - missing.count { it < place }

        /** The place in the listing of the title at [index] of [items]. */
        fun placeOf(index: Int): Int = missing.fold(index) { place, gap -> if (gap <= place) place + 1 else place }
    }

    private val _state = MutableStateFlow(State())
    val state: StateFlow<State> = _state.asStateFlow()
    private var job: Job? = null

    init {
        load()
    }

    /** Loads the next page, unless one is on its way or there are no more. */
    fun more() {
        val current = _state.value
        if (!current.loading && !current.done && current.error == null) load()
    }

    fun retry() {
        if (_state.value.error != null) load()
    }

    /** Loads everything up to and including [place] in one request, for jumping ahead. False when it could not be reached. */
    suspend fun reach(place: Int): Boolean {
        job?.join()
        val current = _state.value
        if (place < current.next) return true
        if (current.done) return false
        load(maxOf(PAGE_SIZE, place + PAGE_SIZE - current.next))
        job?.join()
        return place < _state.value.next
    }

    private fun load(size: Int = PAGE_SIZE) {
        _state.update { it.copy(loading = true, error = null) }
        job = scope.launch {
            val shown = _state.value.items.size
            do {
                when (val page = fetch(Page(_state.value.next, size))) {
                    is PlexResult.Err -> _state.update { it.copy(loading = false, error = page.error) }
                    is PlexResult.Ok -> _state.update { state ->
                        val items = (state.items + page.value.items).distinctBy { it.ratingKey }
                        // A page that adds nothing would be asked for again forever, unless none of its titles could be read.
                        val done = !page.value.hasMore || (items.size == state.items.size && page.value.missing.isEmpty())
                        // Such a page has nothing to scroll to either, so the next one follows by itself.
                        val loading = !done && items.size == shown
                        state.copy(items = items, total = page.value.totalSize ?: items.size, loading = loading, done = done, missing = state.missing + page.value.missing, next = page.value.next)
                    }
                }
            } while (_state.value.loading)
        }
    }

    fun change(update: (MediaItem) -> MediaItem) = _state.update { it.copy(items = it.items.map(update)) }

    fun cancel() {
        job?.cancel()
    }

    private companion object {
        const val PAGE_SIZE = 60
    }
}

enum class LibraryTab(val label: String) {
    Recommended("Recommended"),
    Library("Library"),
    Collections("Collections"),
    Playlists("Playlists"),
    Categories("Categories"),
}

/** One open library: which tab it is on, and what each tab has loaded. Kept while the app runs, so going back finds it as it was. */
class LibraryBrowser(
    val server: VerifiedServer,
    val section: Section,
    private val client: LibraryClient,
    private val scope: CoroutineScope,
) {
    private val _tab = MutableStateFlow(LibraryTab.Recommended)
    val tab: StateFlow<LibraryTab> = _tab.asStateFlow()

    private val _hubs = MutableStateFlow<Remote<List<Hub>>>(Remote.Idle)
    val hubs: StateFlow<Remote<List<Hub>>> = _hubs.asStateFlow()

    private val _collections = MutableStateFlow<Remote<List<MediaCollection>>>(Remote.Idle)
    val collections: StateFlow<Remote<List<MediaCollection>>> = _collections.asStateFlow()

    private val _categories = MutableStateFlow<Remote<List<LibraryCategory>>>(Remote.Idle)
    val categories: StateFlow<Remote<List<LibraryCategory>>> = _categories.asStateFlow()

    private val _types = MutableStateFlow<Remote<List<BrowseType>>>(Remote.Idle)
    val types: StateFlow<Remote<List<BrowseType>>> = _types.asStateFlow()

    /** Filter values by the filter's own path, loaded once its menu opens. */
    private val _values = MutableStateFlow<Map<String, Remote<List<FilterValue>>>>(emptyMap())
    val values: StateFlow<Map<String, Remote<List<FilterValue>>>> = _values.asStateFlow()

    private val _query = MutableStateFlow(LibraryQuery(type = LibraryQuery.defaultType(section.type)))
    val query: StateFlow<LibraryQuery> = _query.asStateFlow()

    private val _items = MutableStateFlow(listing(_query.value))
    val items: StateFlow<PagedItems> = _items.asStateFlow()

    /** The alphabet of the listing on screen; empty when it is not in title order, or the server does not say. */
    private val _letters = MutableStateFlow(LetterIndex(emptyList()))
    val letters: StateFlow<LetterIndex> = _letters.asStateFlow()

    fun loadLetters() {
        val query = _query.value
        _letters.value = LetterIndex(emptyList())
        if (!LetterIndex.applies(query)) return
        scope.launch {
            val loaded = client.letters(server, section.key, query)
            if (loaded is PlexResult.Ok && query == _query.value) _letters.value = loaded.value
        }
    }

    /** Loads every tab, for screens that only show the ones with something in them. */
    fun loadAll() {
        load(_hubs) { client.sectionHubs(server, section.key) }
        load(_collections) { client.collections(server, section.key) }
        load(_categories) { client.categories(server, section.key) }
    }

    private fun listing(query: LibraryQuery) = PagedItems(scope) { page -> client.browse(server, section.key, query, page) }

    init {
        load(_hubs) { client.sectionHubs(server, section.key) }
        load(_types) { client.browseTypes(server, section.key) }
    }

    private fun <T> load(into: MutableStateFlow<Remote<T>>, fetch: suspend () -> PlexResult<T>) {
        if (into.value is Remote.Loading || into.value is Remote.Loaded) return
        into.value = Remote.Loading
        scope.launch { into.value = fetch().toRemote() }
    }

    fun open(tab: LibraryTab) {
        _tab.value = tab
        reload()
    }

    /** Loads what the open tab shows, again if it failed. */
    fun reload() {
        when (_tab.value) {
            LibraryTab.Recommended -> load(_hubs) { client.sectionHubs(server, section.key) }
            LibraryTab.Library -> {
                load(_types) { client.browseTypes(server, section.key) }
                _items.value.retry()
            }
            LibraryTab.Collections -> load(_collections) { client.collections(server, section.key) }
            LibraryTab.Categories -> load(_categories) { client.categories(server, section.key) }
            // The server's playlists are shared by its libraries and live in the view model.
            LibraryTab.Playlists -> Unit
        }
    }

    fun loadValues(filters: List<BrowseFilter>) = filters.forEach { filter ->
        val known = _values.value[filter.key]
        if (known is Remote.Loading || known is Remote.Loaded) return@forEach
        _values.update { it + (filter.key to Remote.Loading) }
        scope.launch {
            val loaded = client.filterValues(server, filter).toRemote()
            _values.update { it + (filter.key to loaded) }
        }
    }

    fun browse(query: LibraryQuery) {
        if (query == _query.value) return
        _items.value.cancel()
        _query.value = query
        _items.value = listing(query)
    }

    /** Opens the Library tab filtered to [category], keeping the section's own item type. */
    fun open(category: LibraryCategory) {
        browse(category.query.let { it.copy(type = it.type ?: LibraryQuery.defaultType(section.type)) })
        open(LibraryTab.Library)
    }

    fun change(update: (MediaItem) -> MediaItem) {
        _items.value.change(update)
        _hubs.update { hubs -> if (hubs is Remote.Loaded) Remote.Loaded(hubs.value.map { hub -> hub.copy(items = hub.items.map(update)) }) else hubs }
    }
}

/** What an item's page knows: the tapped row at once, then the full item, what is in it, and what Play starts. */
data class ItemDetails(
    val item: MediaItem,
    /** Null until they load; empty for items that hold nothing. */
    val children: List<MediaItem>? = null,
    /** Rows of titles like it, for screens that ask for them. */
    val related: List<Hub> = emptyList(),
    val target: PlayState = PlayState.Loading,
    val error: PlexError? = null,
    /** An artist's songs, which its [children], the albums, only stand for. */
    val songs: List<MediaItem> = emptyList(),
) {
    /** What plays when [item] is started here: a song goes on to those around it. */
    fun queueWith(item: MediaItem): List<MediaItem> =
        songs.ifEmpty { children.orEmpty() }.takeIf { item.type == "track" && it.isNotEmpty() } ?: listOf(item)

    /** The music in here that Shuffle mixes; nothing when there is no order to change. */
    val shuffles: List<MediaItem>
        get() = songs.ifEmpty { children.orEmpty() }.filter { it.type == "track" && it.isPlayable }.takeIf { it.size > 1 }.orEmpty()
}

/** What Play does on an item's page. */
sealed interface PlayState {
    data object Loading : PlayState
    data class Ready(val item: MediaItem) : PlayState

    /** Nothing in it can be played. */
    data object Nothing : PlayState
}

/** Keeps the libraries, grids and items opened so far, so going back shows them as they were left. */
class Catalog(private val client: LibraryClient, private val scope: CoroutineScope) {
    private val libraries = mutableMapOf<LibraryRef, LibraryBrowser>()
    private val grids = mutableMapOf<Pair<String, String>, PagedItems>()
    private val people = mutableMapOf<Pair<String, String>, MutableStateFlow<Remote<Appearances>>>()
    private val details = mutableMapOf<Pair<String, String>, MutableStateFlow<ItemDetails>>()

    fun library(server: VerifiedServer, section: Section): LibraryBrowser =
        libraries.getOrPut(LibraryRef(server.machineIdentifier, section.key)) { LibraryBrowser(server, section, client, scope) }

    /** Everything behind a hub's [key]. */
    fun grid(server: VerifiedServer, key: String): PagedItems =
        grids.getOrPut(server.machineIdentifier to key) { PagedItems(scope) { page -> client.hubItems(server, key, page) } }

    private fun titles(server: VerifiedServer, person: String): MutableStateFlow<Remote<Appearances>> =
        people.getOrPut(server.machineIdentifier to person) { MutableStateFlow(Remote.Idle) }

    /** What [server] has with [person] in it. */
    fun appearances(server: VerifiedServer, person: String): StateFlow<Remote<Appearances>> = titles(server, person).asStateFlow()

    /** Loads [appearances]. What is on screen is still right while it does, and when it fails. */
    suspend fun loadAppearances(server: VerifiedServer, person: String) {
        val state = titles(server, person)
        state.update { if (it is Remote.Loaded) it else Remote.Loading }
        val loaded = Cast.appearances(client, server, person)
        state.update { shown ->
            when (loaded) {
                is PlexResult.Ok -> Remote.Loaded(loaded.value)
                is PlexResult.Err -> if (shown is Remote.Loaded) shown else Remote.Failed(loaded.error)
            }
        }
    }

    private fun entry(server: VerifiedServer, item: MediaItem): MutableStateFlow<ItemDetails> =
        details.getOrPut(server.machineIdentifier to item.ratingKey) {
            MutableStateFlow(ItemDetails(item, target = if (item.isPlayable) PlayState.Ready(item) else PlayState.Loading))
        }

    /** [item]'s page, starting from the row that was tapped. */
    fun details(server: VerifiedServer, item: MediaItem): StateFlow<ItemDetails> = entry(server, item).asStateFlow()

    /** Loads [item] in full from its server with everything its page shows. What is on screen stays until each part arrives. */
    suspend fun load(server: VerifiedServer, item: MediaItem) {
        val state = entry(server, item)
        val virtual = item.type == Playlist.TYPE || item.type == MediaCollection.TYPE
        if (!virtual) {
            when (val full = client.metadata(server, item.ratingKey)) {
                is PlexResult.Err -> state.update { it.copy(error = full.error) }
                is PlexResult.Ok -> state.update { current ->
                    val target = if (full.value.isPlayable) PlayState.Ready(full.value) else current.target
                    current.copy(item = full.value, target = target, error = null)
                }
            }
        }
        if (item.type in LEAVES) {
            state.update { it.copy(children = emptyList(), target = if (it.target is PlayState.Loading) PlayState.Nothing else it.target) }
            return
        }
        val children = when (item.type) {
            MediaCollection.TYPE -> client.collectionItems(server, item.ratingKey)
            Playlist.TYPE -> client.playlistItems(server, item.ratingKey)
            else -> client.children(server, item.ratingKey)
        }
        val loaded = when (children) {
            is PlexResult.Err -> return state.update { it.copy(error = children.error, target = PlayState.Nothing) }
            is PlexResult.Ok -> children.value
        }
        state.update { it.copy(children = loaded, error = if (virtual) null else it.error) }
        if (item.type == "artist") {
            val songs = client.songs(server, item.ratingKey)
            return state.update { current ->
                when (songs) {
                    is PlexResult.Err -> current.copy(target = PlayState.Nothing, error = songs.error)
                    is PlexResult.Ok -> current.copy(songs = songs.value, target = PlayTarget.ofList(songs.value)?.let(PlayState::Ready) ?: PlayState.Nothing)
                }
            }
        }
        val target = when (item.type) {
            "show" -> PlayTarget.ofShow(client, server, loaded)
            "season" -> PlexResult.ok(PlayTarget.of(loaded))
            else -> PlexResult.ok(PlayTarget.ofList(loaded))
        }
        state.update { current ->
            when (target) {
                is PlexResult.Err -> current.copy(target = PlayState.Nothing, error = target.error)
                is PlexResult.Ok -> current.copy(target = target.value?.let(PlayState::Ready) ?: PlayState.Nothing)
            }
        }
    }

    /** Adds what is like [item] to its page. Extra rows are not worth a message when they fail. */
    suspend fun loadRelated(server: VerifiedServer, item: MediaItem) {
        val related = client.related(server, item.ratingKey)
        if (related is PlexResult.Ok) entry(server, item).update { it.copy(related = related.value) }
    }

    /** Applies a confirmed change on [server] to everything already loaded from it. */
    fun change(server: VerifiedServer, update: (MediaItem) -> MediaItem) {
        libraries.values.filter { it.server.machineIdentifier == server.machineIdentifier }.forEach { it.change(update) }
        grids.filterKeys { it.first == server.machineIdentifier }.values.forEach { it.change(update) }
        people.filterKeys { it.first == server.machineIdentifier }.values.forEach { state ->
            state.update { if (it is Remote.Loaded) Remote.Loaded(it.value.map(update)) else it }
        }
        details.filterKeys { it.first == server.machineIdentifier }.values.forEach { state ->
            state.update { it.copy(item = update(it.item), children = it.children?.map(update)) }
        }
    }

    fun clear() {
        libraries.clear()
        people.clear()
        grids.values.forEach { it.cancel() }
        grids.clear()
        details.clear()
    }

    private companion object {
        val LEAVES = setOf("movie", "episode", "track", "clip", "photo")
    }
}
