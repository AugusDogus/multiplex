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
import gg.multiplex.core.net.errorOrNull
import gg.multiplex.core.net.valueOrNull
import gg.multiplex.core.reach.ServerLoss
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

internal fun <T> PlexResult<T>.toRemote(): Remote<T> = when (this) {
    is PlexResult.Ok -> Remote.Loaded(value)
    is PlexResult.Err -> Remote.Failed(error)
}

/** What shows while something is read again: that it loads, unless it waits for a server that is gone and fails at once. */
private fun <T> Remote<T>.whileAsked(): Remote<T> = if (this is Remote.Loaded || (this is Remote.Failed && ServerLoss.of(error) != null)) this else Remote.Loading

/**
 * Loads into this what [ask] gets from [client]. Until its server answers, what was kept of it shows,
 * and what shows already stays when it cannot be read again. Whether the server answered.
 */
internal suspend fun <T> MutableStateFlow<Remote<T>>.fill(client: LibraryClient, ask: suspend (LibraryClient) -> PlexResult<T>): Boolean {
    if (value !is Remote.Loaded) {
        value = value.whileAsked()
        val kept = ask(client.kept())
        if (kept is PlexResult.Ok) value = Remote.Loaded(kept.value)
    }
    val fresh = ask(client)
    if (fresh is PlexResult.Ok || value !is Remote.Loaded) value = fresh.toRemote()
    return fresh is PlexResult.Ok
}

/**
 * A listing that loads a page at a time as it is scrolled. A page the server does not send comes from
 * [kept], if it was opened before.
 */
class PagedItems(private val scope: CoroutineScope, private val kept: (suspend (Page) -> PlexResult<ItemsPage>)? = null, private val fetch: suspend (Page) -> PlexResult<ItemsPage>) {
    /**
     * [missing] are the places in the listing whose titles could not be read, and [next] is where the
     * next page starts. One that [isKept] shows something the server has not confirmed.
     */
    data class State(
        val items: List<MediaItem> = emptyList(),
        val total: Int? = null,
        val loading: Boolean = true,
        val done: Boolean = false,
        val error: PlexError? = null,
        val missing: List<Int> = emptyList(),
        val next: Int = 0,
        val isKept: Boolean = false,
    ) {
        /** With [page] behind it, and whether there is anything new to scroll to. */
        internal operator fun plus(page: ItemsPage): State {
            val all = (items + page.items).distinctBy { it.ratingKey }
            // A page that adds nothing would be asked for again forever, unless none of its titles could be read.
            val isOver = !page.hasMore || (all.size == items.size && page.missing.isEmpty())
            return copy(items = all, total = page.totalSize ?: all.size, done = isOver, missing = missing + page.missing, next = page.next, error = null)
        }

        /** Whether there is anything to show by now, if only that it is empty or failed. */
        val hasCome: Boolean get() = items.isNotEmpty() || done || error != null

        /** Which of [items] is at [place] in the listing, or the first after it. */
        fun indexAt(place: Int): Int = place - missing.count { it < place }

        /** The place in the listing of the title at [index] of [items]. */
        fun placeOf(index: Int): Int = missing.fold(index) { place, gap -> if (gap <= place) place + 1 else place }
    }

    private val _state = MutableStateFlow(State())
    val state: StateFlow<State> = _state.asStateFlow()
    private var job: Job? = null

    /** Titles by their place, past the ones that were loaded in a row. */
    private val _ahead = MutableStateFlow<Map<Int, MediaItem>>(emptyMap())
    val ahead: StateFlow<Map<Int, MediaItem>> = _ahead.asStateFlow()

    init {
        load()
    }

    /** Loads the next page, unless one is on its way or there are no more. */
    fun more() {
        val current = _state.value
        if (!current.loading && !current.done && current.error == null) load()
    }

    fun retry() {
        if (_state.value.error != null) if (_state.value.isKept) refresh() else load()
    }

    /**
     * Loads what of the [seen] places is missing, and a little around them, without what comes before.
     * It goes on until all of it is here, so the caller cancels it once other places are on screen.
     */
    suspend fun show(seen: IntRange) {
        val near = (seen.first - LOAD_AHEAD).coerceAtLeast(0)..(seen.last + LOAD_AHEAD)
        while (true) {
            val listed = _state.value
            if (listed.done) return
            val nextPage = listed.next / PAGE_SIZE * PAGE_SIZE
            val isAtEnd = near.last >= listed.next && near.first < nextPage + PAGE_SIZE
            if (isAtEnd && listed.error == null) more()
            // With titles behind it, the gap would be looked at without a word about it.
            if (isAtEnd && listed.error != null && _ahead.value.isNotEmpty()) {
                delay(RETRY_MS)
                retry()
            }
            val last = (listed.total ?: 0) - 1
            val missing = (near.first / PAGE_SIZE..minOf(near.last, last) / PAGE_SIZE).map { it * PAGE_SIZE }
                .filter { page -> page > nextPage && (page..minOf(page + PAGE_SIZE - 1, last)).none { it in _ahead.value } }
            // A list on its way past asks for nothing.
            if (missing.isNotEmpty()) delay(SETTLE_MS)
            val isWhole = missing.map { loadAhead(it) }.all { it }
            if (isWhole) return
            delay(RETRY_MS)
        }
    }

    /** Whether the page that starts at [start] is here now. */
    private suspend fun loadAhead(start: Int): Boolean {
        val page = Page(start, PAGE_SIZE)
        val loaded = fetch(page).valueOrNull() ?: kept?.invoke(page)?.valueOrNull() ?: return false
        val places = (start until start + PAGE_SIZE).filterNot { it in loaded.missing }
        _ahead.update { ahead ->
            // What moved in the listing meanwhile may be here already, and is listed once.
            val others = ahead.filterKeys { it !in start until start + PAGE_SIZE }
            val known = others.values.mapTo(HashSet()) { it.ratingKey }
            others + places.zip(loaded.items).filter { (_, item) -> known.add(item.ratingKey) }
        }
        return true
    }

    /** Reads everything that shows again, in place of it once all of it is here. */
    fun refresh(): Job {
        job?.cancel()
        val shown = _state.value
        _state.update { it.copy(loading = true, error = null) }
        return scope.launch {
            var fresh = State()
            do {
                when (val page = fetch(Page(fresh.next, PAGE_SIZE))) {
                    is PlexResult.Err -> return@launch _state.update { it.copy(loading = false, error = page.error) }
                    is PlexResult.Ok -> fresh += page.value
                }
            } while (!fresh.done && (fresh.next < shown.next || fresh.items.isEmpty()))
            _state.value = fresh.copy(loading = false)
            _ahead.value.keys.map { it / PAGE_SIZE * PAGE_SIZE }.distinct().forEach { loadAhead(it) }
        }.also { job = it }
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
            // The beginning shows at once, and the server's own takes its place.
            var from = _state.value
            if (from.next == 0) kept?.invoke(Page(0, size))?.valueOrNull()?.let { page -> _state.update { (it + page).copy(isKept = true) } }
            val shown = from.items.size
            do {
                val page = Page(from.next, size)
                val fresh = fetch(page)
                val old = if (fresh is PlexResult.Err && from.next > 0) kept?.invoke(page)?.valueOrNull() else null
                from = when {
                    fresh is PlexResult.Ok -> from + fresh.value
                    old != null -> (from + old).copy(isKept = true)
                    else -> _state.value.copy(loading = false, error = fresh.errorOrNull())
                }
                // A page without anything new has nothing to scroll to either, so the next one follows by itself.
                from = from.copy(loading = from.error == null && !from.done && from.items.size == shown)
                _state.value = from
            } while (from.loading)
        }
    }

    fun change(update: (MediaItem) -> MediaItem) {
        _state.update { it.copy(items = it.items.map(update)) }
        _ahead.update { ahead -> ahead.mapValues { (_, item) -> update(item) } }
    }

    fun cancel() {
        job?.cancel()
    }

    private companion object {
        const val PAGE_SIZE = 60

        /** How many titles from the end of what is here the next ones start loading. */
        const val LOAD_AHEAD = 20
        const val SETTLE_MS = 100L
        const val RETRY_MS = 2_000L
    }
}

/**
 * A listing with a slot for each of its titles, so that a grid is as long as the library from the start:
 * those loaded in a row, then one for every place behind them, empty until [PagedItems.show] has it.
 */
class Slots(private val listed: PagedItems.State, ahead: Map<Int, MediaItem>) {
    private val behind: Map<Int, MediaItem> = if (ahead.isEmpty()) ahead else {
        val known = listed.items.mapTo(HashSet()) { it.ratingKey }
        ahead.filter { (place, item) -> place >= listed.next && item.ratingKey !in known }
    }

    /** One that failed ends where it got to, and says so there. */
    val size: Int = listed.items.size + if (listed.done || (listed.error != null && behind.isEmpty())) 0 else ((listed.total ?: 0) - listed.next).coerceAtLeast(0)

    operator fun get(slot: Int): MediaItem? = listed.items.getOrNull(slot) ?: behind[placeOf(slot)]

    /** What is here on either side of [slot] without a gap: the photos or songs that one goes on to. */
    fun around(slot: Int): List<MediaItem> {
        val before = (slot downTo 0).asSequence().map(::get).takeWhile { it != null }.filterNotNull().toList().asReversed()
        return before + (slot + 1 until size).asSequence().map(::get).takeWhile { it != null }.filterNotNull()
    }

    fun key(slot: Int): Any = get(slot)?.ratingKey ?: placeOf(slot)

    /** The place in the listing of what is in [slot]. */
    fun placeOf(slot: Int): Int = if (slot < listed.items.size) listed.placeOf(slot) else listed.next + slot - listed.items.size

    fun slotOf(place: Int): Int = if (place < listed.next) listed.indexAt(place) else listed.items.size + place - listed.next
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
    /** What a page of its own shows of the library; null for the library itself. */
    category: LibraryCategory? = null,
) {
    private val hubsOf: suspend (LibraryClient) -> PlexResult<List<Hub>> = { it.sectionHubs(server, section.key) }
    private val typesOf: suspend (LibraryClient) -> PlexResult<List<BrowseType>> = { it.browseTypes(server, section.key) }
    private val collectionsOf: suspend (LibraryClient) -> PlexResult<List<MediaCollection>> = { it.collections(server, section.key) }
    private val categoriesOf: suspend (LibraryClient) -> PlexResult<List<LibraryCategory>> = { it.categories(server, section.key) }

    /** What is being loaded, and what shows from before because its server did not answer. */
    private val busy = mutableSetOf<StateFlow<*>>()
    private val old = mutableSetOf<StateFlow<*>>()

    private val _tab = MutableStateFlow(if (category == null) LibraryTab.Recommended else LibraryTab.Library)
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

    private val _query = MutableStateFlow(category?.let(::queryOf) ?: LibraryQuery(type = LibraryQuery.defaultType(section.type)))
    val query: StateFlow<LibraryQuery> = _query.asStateFlow()

    /** The listings opened so far, which are there at once when they are chosen again. */
    private val listings = mutableMapOf(_query.value to listing(_query.value))
    private var turning: Job? = null

    /** The listing on screen. It stays until the one that [query] asks for has something to show. */
    private val _items = MutableStateFlow(listings.getValue(_query.value))
    val items: StateFlow<PagedItems> = _items.asStateFlow()

    /** The alphabet of the listing on screen; empty when it is not in title order, or the server does not say. */
    private val _letters = MutableStateFlow(LetterIndex(emptyList()))
    val letters: StateFlow<LetterIndex> = _letters.asStateFlow()

    private var lettersBackwards = false

    /** Loads [letters], from A to Z. With [backwards] also for a listing from Z to A. */
    fun loadLetters(backwards: Boolean = lettersBackwards) {
        lettersBackwards = backwards
        val query = _query.value
        val forwards = if (backwards) query.copy(sort = query.sort.copy(descending = false)) else query
        _letters.value = LetterIndex(emptyList())
        if (!LetterIndex.applies(forwards)) return
        scope.launch {
            val loaded = client.letters(server, section.key, forwards).valueOrNull() ?: client.kept().letters(server, section.key, forwards).valueOrNull()
            // The titles before these are still on screen while a slow server is asked.
            _items.first { query != _query.value || it === listings[query] }
            if (loaded != null && query == _query.value) _letters.value = loaded
        }
    }

    /** Loads every tab, for screens that only show the ones with something in them. */
    fun loadAll() {
        load(_hubs, hubsOf)
        load(_collections, collectionsOf)
        load(_categories, categoriesOf)
    }

    private fun listing(query: LibraryQuery) = PagedItems(scope, kept = { page -> client.kept().browse(server, section.key, query, page) }) { page -> client.browse(server, section.key, query, page) }

    init {
        if (category == null) load(_hubs, hubsOf)
        load(_types, typesOf)
    }

    private fun <T> load(into: MutableStateFlow<Remote<T>>, ask: suspend (LibraryClient) -> PlexResult<T>): Job? {
        if (into in busy || (into.value is Remote.Loaded && into !in old)) return null
        busy += into
        into.value = into.value.whileAsked()
        return scope.launch {
            if (into.fill(client, ask)) old -= into else old += into
            busy -= into
        }
    }

    private fun <T> again(into: MutableStateFlow<Remote<T>>, ask: suspend (LibraryClient) -> PlexResult<T>): Job? {
        if (into.value is Remote.Idle) return null
        old += into
        return load(into, ask)
    }

    /** Reads what the open tab shows again, in place of it, and returns once that is done. */
    suspend fun refreshTab() {
        when (_tab.value) {
            LibraryTab.Recommended -> again(_hubs, hubsOf)
            LibraryTab.Library -> {
                again(_types, typesOf)
                _items.value.refresh()
            }
            LibraryTab.Collections -> again(_collections, collectionsOf)
            LibraryTab.Categories -> again(_categories, categoriesOf)
            LibraryTab.Playlists -> null
        }?.join()
    }

    /** Reads again what was opened, and what failed. */
    fun refresh() {
        again(_hubs, hubsOf)
        again(_types, typesOf)
        again(_collections, collectionsOf)
        again(_categories, categoriesOf)
        onlyShown()
        _items.value.refresh()
        loadLetters()
    }

    fun open(tab: LibraryTab) {
        _tab.value = tab
        reload()
    }

    /** Loads what the open tab shows, again if it failed. */
    fun reload() {
        when (_tab.value) {
            LibraryTab.Recommended -> load(_hubs, hubsOf)
            LibraryTab.Library -> {
                load(_types, typesOf)
                _items.value.retry()
            }
            LibraryTab.Collections -> load(_collections, collectionsOf)
            LibraryTab.Categories -> load(_categories, categoriesOf)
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

    fun browse(query: LibraryQuery) = browse(query, keepsShown = true)

    /** Turns to [query]. Without [keepsShown] its skeleton shows until it is here, rather than the titles of another one. */
    private fun browse(query: LibraryQuery, keepsShown: Boolean) {
        if (query == _query.value) return
        _query.value = query
        turning?.cancel()
        val before = listings[query]
        val next = before ?: listing(query).also { listings[query] = it }
        before?.refresh()
        // Not through a coroutine, which would leave what is here already to the next frame.
        if (!keepsShown || next.state.value.hasCome) _items.value = next else turning = scope.launch {
            next.state.first { it.hasCome }
            _items.value = next
        }
    }

    /** Opens the Library tab filtered to [category], keeping the section's own item type. */
    fun open(category: LibraryCategory) {
        browse(queryOf(category), keepsShown = false)
        open(LibraryTab.Library)
    }

    private fun queryOf(category: LibraryCategory): LibraryQuery = category.query.let { it.copy(type = it.type ?: LibraryQuery.defaultType(section.type)) }

    /** Forgets the listings that are not on screen, whose titles may have changed since. */
    private fun onlyShown() {
        listings.values.removeAll { it !== _items.value && it !== listings[_query.value] }
    }

    fun change(update: (MediaItem) -> MediaItem) {
        onlyShown()
        listings.values.forEach { it.change(update) }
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
    private val categoryPages = mutableMapOf<Pair<LibraryRef, String>, LibraryBrowser>()
    private val grids = mutableMapOf<Pair<String, String>, PagedItems>()
    private val people = mutableMapOf<Pair<String, String>, MutableStateFlow<Remote<Appearances>>>()
    private val details = mutableMapOf<Pair<String, String>, MutableStateFlow<ItemDetails>>()
    private val categories = mutableMapOf<LibraryRef, MutableStateFlow<Remote<List<LibraryCategory>>>>()

    private fun browsed(source: LibrarySource.OnServer) = categories.getOrPut(source.ref) { MutableStateFlow(Remote.Idle) }

    /** The categories of [source], for a page that shows nothing else of the library. */
    fun categories(source: LibrarySource.OnServer): StateFlow<Remote<List<LibraryCategory>>> = browsed(source).asStateFlow()

    suspend fun loadCategories(source: LibrarySource.OnServer) {
        browsed(source).fill(client) { it.categories(source.server, source.section.key) }
    }

    fun library(server: VerifiedServer, section: Section): LibraryBrowser =
        libraries.getOrPut(LibraryRef(server.machineIdentifier, section.key)) { LibraryBrowser(server, section, client, scope) }

    /** The titles of [category] on a page of their own, which leaves the library itself as it was. */
    fun category(source: LibrarySource.OnServer, category: LibraryCategory): LibraryBrowser =
        categoryPages.getOrPut(source.ref to category.key) { LibraryBrowser(source.server, source.section, client, scope, category) }

    private fun browsers(machineIdentifier: String): List<LibraryBrowser> =
        (libraries.values + categoryPages.values).filter { it.server.machineIdentifier == machineIdentifier }

    /** Everything behind a hub's [key]. */
    fun grid(server: VerifiedServer, key: String): PagedItems =
        grids.getOrPut(server.machineIdentifier to key) { PagedItems(scope, kept = { page -> client.kept().hubItems(server, key, page) }) { page -> client.hubItems(server, key, page) } }

    private fun titles(server: VerifiedServer, person: String): MutableStateFlow<Remote<Appearances>> =
        people.getOrPut(server.machineIdentifier to person) { MutableStateFlow(Remote.Idle) }

    /** What [server] has with [person] in it. */
    fun appearances(server: VerifiedServer, person: String): StateFlow<Remote<Appearances>> = titles(server, person).asStateFlow()

    /** Loads [appearances]. What is on screen is still right while it does, and when it fails. */
    suspend fun loadAppearances(server: VerifiedServer, person: String) {
        titles(server, person).fill(client) { Cast.appearances(it, server, person) }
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
        if (state.value.children == null) {
            // All of it comes at once, so that nothing on the page moves twice.
            val before = state.value
            val kept = MutableStateFlow(before)
            withContext(Dispatchers.Default) { read(client.kept(), server, item, kept, isKept = true) }
            state.compareAndSet(before, kept.value)
        }
        read(client, server, item, state, isKept = false)
    }

    /** What was not kept says nothing: the server is asked next. */
    private suspend fun read(client: LibraryClient, server: VerifiedServer, item: MediaItem, state: MutableStateFlow<ItemDetails>, isKept: Boolean) {
        fun failed(error: PlexError) {
            if (!isKept) state.update { it.copy(error = error, target = if (it.target is PlayState.Loading) PlayState.Nothing else it.target) }
        }
        val virtual = item.type == Playlist.TYPE || item.type == MediaCollection.TYPE
        if (!virtual) {
            when (val full = client.metadata(server, item.ratingKey)) {
                is PlexResult.Err -> if (isKept && item.type in LEAVES) return else if (!isKept) state.update { it.copy(error = full.error) }
                is PlexResult.Ok -> state.update { current ->
                    val target = if (full.value.isPlayable) PlayState.Ready(full.value) else current.target
                    current.copy(item = full.value, target = target, error = null)
                }
            }
        }
        if (item.type in LEAVES) {
            // One that could not be read is not complete, and its page says why.
            state.update { it.copy(children = emptyList<MediaItem>().takeIf { _ -> it.error == null } ?: it.children, target = if (it.target is PlayState.Loading) PlayState.Nothing else it.target) }
            return
        }
        val children = when (item.type) {
            MediaCollection.TYPE -> client.collectionItems(server, item.ratingKey)
            Playlist.TYPE -> client.playlistItems(server, item.ratingKey)
            else -> client.children(server, item.ratingKey)
        }
        val loaded = when (children) {
            is PlexResult.Err -> return failed(children.error)
            is PlexResult.Ok -> children.value
        }
        // The tile it was opened from may have counted before something was added.
        state.update { it.copy(item = if (virtual) it.item.copy(leafCount = loaded.size) else it.item, children = loaded, error = if (virtual) null else it.error) }
        if (item.type == "artist") {
            val songs = client.leaves(server, item.ratingKey)
            return when (songs) {
                is PlexResult.Err -> failed(songs.error)
                is PlexResult.Ok -> state.update { it.copy(songs = songs.value, target = PlayTarget.ofList(songs.value)?.let(PlayState::Ready) ?: PlayState.Nothing) }
            }
        }
        val target = when (item.type) {
            "show" -> PlayTarget.ofShow(client, server, loaded)
            "season" -> PlexResult.ok(PlayTarget.of(loaded))
            else -> PlexResult.ok(PlayTarget.ofList(loaded))
        }
        when (target) {
            is PlexResult.Err -> failed(target.error)
            is PlexResult.Ok -> state.update { it.copy(target = target.value?.let(PlayState::Ready) ?: PlayState.Nothing) }
        }
    }

    /** Changes what the page of [playlist] lists, before its server is told or after it refused. */
    fun arrange(server: VerifiedServer, playlist: MediaItem, change: (List<MediaItem>) -> List<MediaItem>) = entry(server, playlist).update { current ->
        val children = change(current.children ?: return@update current)
        current.copy(item = current.item.copy(leafCount = children.size), children = children, target = PlayTarget.ofList(children)?.let(PlayState::Ready) ?: PlayState.Nothing)
    }

    /** Adds what is like [item] to its page. Extra rows are not worth a message when they fail. */
    suspend fun loadRelated(server: VerifiedServer, item: MediaItem) {
        val state = entry(server, item)
        if (state.value.related.isEmpty()) client.kept().related(server, item.ratingKey).valueOrNull()?.let { kept -> state.update { it.copy(related = kept) } }
        client.related(server, item.ratingKey).valueOrNull()?.let { related -> state.update { it.copy(related = related) } }
    }

    /** The server with [machineIdentifier] is back: reads again what was opened of it. Pages of a title do so themselves. */
    fun refresh(machineIdentifier: String) {
        browsers(machineIdentifier).forEach { it.refresh() }
        grids.filterKeys { it.first == machineIdentifier }.values.forEach { it.refresh() }
    }

    /** Applies a confirmed change on [server] to everything already loaded from it. */
    fun change(server: VerifiedServer, update: (MediaItem) -> MediaItem) {
        browsers(server.machineIdentifier).forEach { it.change(update) }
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
        categoryPages.clear()
        people.clear()
        grids.values.forEach { it.cancel() }
        grids.clear()
        details.clear()
    }

    private companion object {
        val LEAVES = setOf("movie", "episode", "track", "clip", "photo")
    }
}
