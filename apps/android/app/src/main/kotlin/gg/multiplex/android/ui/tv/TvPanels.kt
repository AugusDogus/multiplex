package gg.multiplex.android.ui.tv

import androidx.compose.foundation.focusable
import androidx.compose.foundation.gestures.animateScrollBy
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.text.input.InputTransformation
import androidx.compose.foundation.text.input.rememberTextFieldState
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.Logout
import androidx.compose.material.icons.automirrored.filled.PlaylistAdd
import androidx.compose.material.icons.automirrored.outlined.Article
import androidx.compose.material.icons.filled.Dns
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.PersonAdd
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.PushPin
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Replay
import androidx.compose.material.icons.outlined.Delete
import androidx.compose.material.icons.outlined.Info
import androidx.compose.material.icons.outlined.PlayCircle
import androidx.compose.material.icons.outlined.Tv
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.type
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.PlayState
import gg.multiplex.android.Remote
import gg.multiplex.android.RoomRequest
import gg.multiplex.android.TogetherState
import gg.multiplex.android.downloads.DownloadManager
import gg.multiplex.android.downloads.downloadStatus
import gg.multiplex.android.ui.ItemSheet
import gg.multiplex.android.ui.YOU
import gg.multiplex.android.ui.screens.ABOUT
import gg.multiplex.android.ui.screens.INVITE_FRIENDS
import gg.multiplex.android.ui.screens.ItemAction
import gg.multiplex.android.ui.screens.LEAVE_ROOM
import gg.multiplex.android.ui.screens.NOT_AFFILIATED
import gg.multiplex.android.ui.screens.PLAYBACK
import gg.multiplex.android.ui.screens.ROOM
import gg.multiplex.android.ui.screens.SERVER
import gg.multiplex.android.ui.screens.SETTINGS
import gg.multiplex.android.ui.screens.SOURCE_URL
import gg.multiplex.android.ui.screens.SWITCH_PROFILE
import gg.multiplex.android.ui.screens.SeatRow
import gg.multiplex.android.ui.screens.VERSION
import gg.multiplex.android.ui.screens.WATCH_TOGETHER
import gg.multiplex.android.ui.screens.WatchlistToggle
import gg.multiplex.android.ui.screens.connectionLabel
import gg.multiplex.android.ui.screens.createRoomLabel
import gg.multiplex.android.ui.screens.invitable
import gg.multiplex.android.ui.screens.itemMenu
import gg.multiplex.android.ui.screens.playlistTargets
import gg.multiplex.android.ui.screens.profileLabel
import gg.multiplex.android.ui.screens.runItemAction
import gg.multiplex.android.ui.screens.seatsHere
import gg.multiplex.android.ui.screens.timeLeft
import gg.multiplex.android.ui.screens.unfinishedDownloads
import gg.multiplex.android.ui.screens.viewers
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.account.Friend
import gg.multiplex.core.account.HomePin
import gg.multiplex.core.account.HomeUser
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaReport
import gg.multiplex.core.media.Playlist
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.launch

/** The panel on top. Each reads what it needs, so one that is open follows what changes. */
@Composable
internal fun TvPanelHost(panel: TvPanel, home: Home?, viewModel: AppViewModel, nav: TvNavigator, active: Boolean) {
    val focus = nav.focus(panel)
    when (panel) {
        is TvPanel.Options -> OptionsPanel(panel, viewModel, nav, focus, active)
        is TvPanel.Summary -> TvTextPanel(panel.stage.title, focus, active) { item { Paragraph(panel.stage.summary.orEmpty()) } }
        is TvPanel.Playlists -> PlaylistsPanel(panel, viewModel, nav, focus, active)
        is TvPanel.Info -> InfoPanel(panel, viewModel, focus, active)
        is TvPanel.Room -> RoomPanel(panel, viewModel, nav, focus, active)
        TvPanel.Account -> AccountPanel(home, viewModel, nav, focus, active)
        TvPanel.Servers -> if (home != null) ServersPanel(home, viewModel, nav, focus, active)
        is TvPanel.Profiles -> ProfilesPanel(panel, viewModel, nav, focus, active)
        is TvPanel.ProfilePin -> PinPanel(panel, viewModel, focus, active)
        TvPanel.StartRoom -> StartRoomPanel(viewModel, focus, active)
        TvPanel.Invite -> InvitePanel(viewModel, nav, focus, active)
        is TvPanel.Filter -> FilterPanel(panel.page, viewModel, nav, focus, active)
        is TvPanel.FilterValues -> FilterValuesPanel(panel, viewModel, nav, focus, active)
        is TvPanel.Sort -> SortPanel(panel.page, viewModel, nav, focus, active)
        is TvPanel.Type -> TypePanel(panel.page, viewModel, nav, focus, active)
        is TvPanel.LibraryOptions -> LibraryPanel(panel, viewModel, nav, focus, active)
        is TvPanel.Unfinished -> if (home != null) UnfinishedPanel(panel, home, viewModel, nav, focus, active)
        is TvPanel.Program -> ProgramPanel(panel, nav, focus, active)
        TvPanel.PlayerSettings -> PlayerSettingsPanel(viewModel, nav, focus, active)
        TvPanel.PlayerRoom -> PlayerRoomPanel(viewModel, nav, focus, active)
        is TvPanel.PlayerSetting -> PlayerSettingPanel(panel.pane, viewModel, nav, focus, active)
        TvPanel.Playback -> PlaybackPanel(viewModel, nav, focus, active)
        is TvPanel.PlaybackChoices -> PlaybackChoicesPanel(panel.setting, viewModel, nav, focus, active)
        TvPanel.About -> TvTextPanel(ABOUT, focus, active) {
            item { Paragraph(VERSION) }
            item { Paragraph(NOT_AFFILIATED) }
            item { Paragraph("The source code is at ${SOURCE_URL.removePrefix("https://")}.") }
        }
    }
}

internal const val CONFIRM_DELETE = "Press again to delete"

@Composable
private fun OptionsPanel(panel: TvPanel.Options, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val (server, listed) = panel
    val details by remember(panel) { viewModel.catalog.details(server, listed) }.collectAsStateWithLifecycle()
    // A card of a show or an album does not know what playing it starts; its own page does.
    LaunchedEffect(panel) { if (details.target is PlayState.Loading) viewModel.loadDetails(server, listed) }
    val item = details.item
    val watchlistState by viewModel.watchlist.collectAsStateWithLifecycle()
    val watchlist = WatchlistToggle.of(item, watchlistState)
    val downloads by viewModel.downloads.collectAsStateWithLifecycle()
    val download = viewModel.scopeOn(server)?.let { DownloadManager.scoped(downloads, it)[item.ratingKey] }
    val canQueue = remember(item) { viewModel.canQueue(server, item) }
    var confirming by remember(panel) { mutableStateOf(false) }
    val target = (details.target as? PlayState.Ready)?.item
    val siblings = target?.let(details::queueWith).orEmpty()
    val resuming = target?.let(::timeLeft) != null
    val stage = TvStage.of(server, item)

    val entries = buildList {
        if (!panel.onPage) {
            if (details.target != PlayState.Nothing) {
                add(PanelEntry("play", if (resuming) "Resume" else "Play", icon = Icons.Default.PlayArrow, busy = target == null) { target?.let { nav.play(server, it, siblings) } })
            }
            add(PanelEntry("details", "Details", icon = Icons.Outlined.Info) { nav.push(TvPage.Item(server, item)) })
        }
        if (resuming) add(PanelEntry("restart", "Start Over", icon = Icons.Default.Replay) { nav.play(server, target, startMs = 0) })
        if (panel.onPage && (stage.summary?.length ?: 0) > SUMMARY_FITS) add(PanelEntry("summary", "Read Summary", icon = Icons.AutoMirrored.Outlined.Article) { nav.openPanel(TvPanel.Summary(stage)) })
        if (panel.onPage && item.type == "episode") {
            item.grandparentRatingKey?.let { show ->
                val title = item.grandparentTitle ?: "Show"
                add(PanelEntry("show", "Go to Show", icon = Icons.Outlined.Tv) { nav.push(TvPage.Item(server, MediaItem(show, "/library/metadata/$show", "show", title))) })
            }
        }
        itemMenu(item, watchlist, canQueue, download, onPage = panel.onPage)
            // The Watchlist has a button of its own beside this menu.
            .filterNot { panel.onPage && it.action in setOf(ItemAction.AddToWatchlist, ItemAction.RemoveFromWatchlist) }
            .forEach { (action, enabled) ->
                val warn = action == ItemAction.DeleteDownload && confirming
                add(
                    PanelEntry(action.name, if (warn) CONFIRM_DELETE else action.label, icon = action.icon, enabled = enabled, warn = warn) {
                        if (action == ItemAction.DeleteDownload && !confirming) {
                            confirming = true
                        } else {
                            nav.clearPanels()
                            runItemAction(action, server, item, watchlist, viewModel) { sheet ->
                                when (sheet) {
                                    is ItemSheet.Playlists -> nav.openPanel(TvPanel.Playlists(server, item))
                                    is ItemSheet.Info -> nav.openPanel(TvPanel.Info(server, item))
                                    is ItemSheet.ContinueWatching -> Unit
                                }
                            }
                        }
                    },
                )
            }
    }
    val playlists by viewModel.playlists.collectAsStateWithLifecycle()
    val playlist = if (item.type != Playlist.TYPE) null else (playlists[server.machineIdentifier] as? Remote.Loaded)?.value?.firstOrNull { it.ratingKey == item.ratingKey }
    val deletion = playlist?.let {
        PanelEntry("delete-playlist", if (confirming) CONFIRM_DELETE else "Delete Playlist", icon = Icons.Outlined.Delete, warn = confirming) {
            if (confirming) {
                nav.clearPanels()
                if (panel.onPage) nav.pop()
                viewModel.deletePlaylist(server, it)
            } else {
                confirming = true
            }
        }
    }
    TvPanelList(focus, active, MediaFacts.title(item), entries + listOfNotNull(deletion), subtitle = MediaFacts.secondaryTitle(item))
}

/** How far a download is, a way to end it, and to go on when it stopped. It closes once the download is over. */
@Composable
private fun UnfinishedPanel(panel: TvPanel.Unfinished, home: Home, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val open = unfinishedDownloads(home, viewModel).firstOrNull { (ticket, _) -> ticket.key == panel.key }
    LaunchedEffect(open == null) { if (open == null) nav.popPanel() }
    val (ticket, state) = open ?: return
    val entries = listOfNotNull(
        PanelEntry("retry", "Try Again", icon = Icons.Default.Refresh) { viewModel.retryDownload(ticket) }.takeIf { state.canRetry },
        PanelEntry("cancel", ItemAction.CancelDownload.label, icon = ItemAction.CancelDownload.icon) { viewModel.cancelDownload(ticket.key) },
    )
    TvPanelList(focus, active, MediaFacts.title(ticket.record.item), entries, subtitle = MediaFacts.secondaryTitle(ticket.record.item), note = downloadStatus(state))
}

@Composable
private fun PlaylistsPanel(panel: TvPanel.Playlists, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val (server, item) = panel
    val all by viewModel.playlists.collectAsStateWithLifecycle()
    val playlists = all[server.machineIdentifier] ?: Remote.Loading
    val scope = rememberCoroutineScope()
    val field = rememberTextFieldState()
    val name = field.text.toString()
    var saving by remember { mutableStateOf<String?>(null) }
    LaunchedEffect(server) { viewModel.loadPlaylists(server) }
    fun save(key: String, work: suspend () -> Boolean) {
        if (saving != null) return
        saving = key
        scope.launch {
            if (work()) nav.popPanel()
            saving = null
        }
    }
    val create = { if (name.isNotBlank()) save("new") { viewModel.createPlaylist(server, name, item) } }
    val entries = buildList {
        if (name.isNotBlank()) add(PanelEntry("create", "Create \"${name.trim()}\"", icon = Icons.AutoMirrored.Filled.PlaylistAdd, busy = saving == "new") { create() })
        playlistTargets(item, playlists).orEmpty().forEach { playlist ->
            add(
                PanelEntry("playlist:${playlist.ratingKey}", playlist.title, value = playlist.leafCount?.let(MediaFormat::itemCount), busy = saving == playlist.ratingKey) {
                    save(playlist.ratingKey) { viewModel.addToPlaylist(server, playlist, item) }
                },
            )
        }
        if (playlists is Remote.Failed) add(PanelEntry("retry", "Try Again", icon = Icons.Default.Replay) { viewModel.loadPlaylists(server) })
    }
    TvPanelList(
        focus,
        active,
        ItemAction.AddToPlaylist.label,
        entries,
        subtitle = MediaFacts.title(item),
        waiting = "Loading playlists".takeIf { playlists is Remote.Loading || playlists is Remote.Idle },
        note = (playlists as? Remote.Failed)?.error?.message ?: "No playlists yet. Name a new one above.".takeIf { playlists is Remote.Loaded && entries.isEmpty() },
        header = { TvTextField(FocusSpot("name", "name"), field, "New playlist name", create, options = KeyboardOptions(imeAction = ImeAction.Done)) },
        headerRows = listOf(FocusRow("name", listOf("name"), start = true)),
    )
}

@Composable
private fun RoomPanel(panel: TvPanel.Room, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val together by viewModel.together.collectAsStateWithLifecycle()
    val room = (together as? TogetherState.Lobby)?.rooms?.firstOrNull { it.id == panel.id }
    LaunchedEffect(room == null) { if (room == null) nav.popPanel() }
    if (room == null) return
    TvPanelList(
        focus,
        active,
        panel.title,
        listOf(
            PanelEntry("join", "Join", icon = Icons.Default.Groups) {
                nav.clearPanels()
                viewModel.joinRoom(room)
            },
            PanelEntry("remove", "Remove", icon = Icons.Outlined.Delete) {
                nav.clearPanels()
                viewModel.removeRoom(room)
            },
        ),
        subtitle = WATCH_TOGETHER,
    )
}

/** The account's other people to switch to, and who is signed in. */
private fun profileEntries(people: List<HomeUser>, signedIn: String?, viewModel: AppViewModel, nav: TvNavigator, heading: String? = null): List<PanelEntry> = people.mapIndexed { index, person ->
    val current = person.uuid == signedIn
    PanelEntry("profile:${person.uuid}", person.title, detail = profileLabel(person), face = person.title to person.thumb, checked = current, opens = person.pinProtected && !current, heading = heading.takeIf { index == 0 }) {
        when {
            current -> nav.popPanel()
            person.pinProtected -> nav.openPanel(TvPanel.ProfilePin(person))
            else -> viewModel.switchProfile(person, null)
        }
    }
}

@Composable
private fun ProfilesPanel(panel: TvPanel.Profiles, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val profiles by viewModel.profiles.collectAsStateWithLifecycle()
    TvPanelList(focus, active, SWITCH_PROFILE, profileEntries((profiles as? Remote.Loaded)?.value.orEmpty(), panel.current, viewModel, nav))
}

@Composable
private fun AccountPanel(home: Home?, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val profiles by viewModel.profiles.collectAsStateWithLifecycle()
    val user = home?.session?.user
    val people = (profiles as? Remote.Loaded)?.value.orEmpty()
    val entries = buildList {
        if (user != null && people.size > 1) addAll(profileEntries(people, user.uuid, viewModel, nav, heading = "Profiles"))
        val several = home != null && home.servers.size > 1
        if (several) add(PanelEntry("servers", SERVER, value = home.server.name, icon = Icons.Default.Dns, opens = true, heading = SETTINGS) { nav.openPanel(TvPanel.Servers) })
        add(PanelEntry("playback", PLAYBACK, icon = Icons.Outlined.PlayCircle, opens = true, heading = SETTINGS.takeIf { !several }) { nav.openPanel(TvPanel.Playback) })
        add(PanelEntry("about", ABOUT, icon = Icons.Outlined.Info, opens = true) { nav.openPanel(TvPanel.About) })
        add(PanelEntry("sign-out", "Sign Out", icon = Icons.AutoMirrored.Filled.Logout, heading = "Account", onClick = viewModel::signOut))
    }
    TvPanelList(focus, active, user?.title ?: YOU, entries, subtitle = user?.let { listOfNotNull(it.email, it.plexPassLabel.takeIf { _ -> it.hasPlexPass }).joinToString(" · ") })
}

@Composable
private fun ServersPanel(home: Home, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val entries = home.servers.map { server ->
        val current = server.machineIdentifier == home.server.machineIdentifier
        PanelEntry(server.machineIdentifier, server.name, detail = connectionLabel(server), icon = Icons.Default.Dns, checked = current) {
            if (current) nav.popPanel() else viewModel.switchServer(server)
        }
    }
    TvPanelList(focus, active, SERVER, entries)
}

private const val PIN_DIGITS = 4

/** Plex Home PINs are four digits; anything else is refused as it is typed. */
private val PinDigits = InputTransformation { if (length > PIN_DIGITS || !asCharSequence().all { it in '0'..'9' }) revertAllChanges() }

@Composable
private fun PinPanel(panel: TvPanel.ProfilePin, viewModel: AppViewModel, focus: TvFocus, active: Boolean) {
    val user = panel.user
    val error by viewModel.profilePinError.collectAsStateWithLifecycle()
    val field = rememberTextFieldState()
    val pin = field.text.toString()
    DisposableEffect(viewModel) { onDispose { viewModel.clearProfilePinError() } }
    val submit = { viewModel.switchProfile(user, pin) }
    TvPanelList(
        focus,
        active,
        user.title,
        listOf(PanelEntry("switch", "Switch", icon = Icons.Default.PlayArrow, enabled = HomePin.parse(pin) != null) { submit() }),
        subtitle = "Enter this profile's PIN.",
        note = error?.takeIf { it.userUuid == user.uuid }?.message,
        header = {
            TvTextField(
                FocusSpot("pin", "pin"),
                field,
                "4-digit PIN",
                onDone = { if (HomePin.parse(pin) != null) submit() },
                options = KeyboardOptions(keyboardType = KeyboardType.NumberPassword, imeAction = ImeAction.Done),
                accepts = PinDigits,
                secret = true,
            )
        },
        headerRows = listOf(FocusRow("pin", listOf("pin"), start = true)),
    )
}

/** Friends to ask along, with the action that uses the picks first, so it is always one press up. */
@Composable
private fun FriendsPanel(title: String, subtitle: String, empty: String, already: Set<Long>, viewModel: AppViewModel, busy: Boolean, focus: TvFocus, active: Boolean, confirm: (Set<Long>) -> PanelEntry?) {
    val friends by viewModel.friends.collectAsStateWithLifecycle()
    var picked by remember { mutableStateOf(emptySet<Long>()) }
    LaunchedEffect(Unit) { viewModel.loadFriends() }
    val list: List<Friend> = (friends as? Remote.Loaded)?.value?.let { invitable(it, already) }.orEmpty()
    val entries = buildList {
        confirm(picked)?.let(::add)
        list.forEachIndexed { index, friend ->
            val on = friend.id in picked
            add(
                PanelEntry(
                    "friend:${friend.id}",
                    friend.displayName,
                    detail = friend.username?.takeIf { it.isNotBlank() && it != friend.displayName },
                    face = friend.displayName to friend.thumb,
                    checked = on,
                    enabled = !busy,
                    heading = "Friends".takeIf { index == 0 },
                ) { picked = if (on) picked - friend.id else picked + friend.id },
            )
        }
        if (friends is Remote.Failed) add(PanelEntry("retry", "Try Again", icon = Icons.Default.Replay, onClick = viewModel::retryFriends))
    }
    TvPanelList(
        focus,
        active,
        title,
        entries,
        subtitle,
        waiting = "Loading Plex friends".takeIf { friends is Remote.Loading || friends is Remote.Idle },
        note = (friends as? Remote.Failed)?.error?.message ?: empty.takeIf { friends is Remote.Loaded && list.isEmpty() },
    )
}

@Composable
private fun StartRoomPanel(viewModel: AppViewModel, focus: TvFocus, active: Boolean) {
    val picker by viewModel.friendPicker.collectAsStateWithLifecycle()
    val request by viewModel.roomRequest.collectAsStateWithLifecycle()
    val pick = picker ?: return
    val picked = pick.media
    FriendsPanel(
        WATCH_TOGETHER,
        MediaFacts.title(picked.item),
        "No Plex friends yet. Add friends at plex.tv to invite them, or create a room for yourself.",
        emptySet(),
        viewModel,
        request != null,
        focus,
        active,
    ) { invited ->
        PanelEntry("create", createRoomLabel(invited.size), icon = Icons.Default.Groups, busy = request == RoomRequest.Starting(picked.item.ratingKey)) { viewModel.startWatchTogether(pick, invited) }
    }
}

@Composable
private fun InvitePanel(viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val together by viewModel.together.collectAsStateWithLifecycle()
    val room = (together as? TogetherState.InRoom)?.room
    LaunchedEffect(room == null) { if (room == null) nav.popPanel() }
    if (room == null) return
    val scope = rememberCoroutineScope()
    var sending by remember { mutableStateOf(false) }
    FriendsPanel(INVITE_FRIENDS, room.title, "Everyone you can invite is already in this room.", room.users.map { it.id }.toSet(), viewModel, sending, focus, active) { invited ->
        PanelEntry("invite", if (invited.isEmpty()) "Invite" else "Invite ${invited.size}", icon = Icons.Default.Groups, enabled = invited.isNotEmpty(), busy = sending) {
            sending = true
            scope.launch {
                val sent = viewModel.inviteToRoom(invited)
                sending = false
                if (sent) nav.popPanel()
            }
        }
    }
}

/** Who is watching along, asking more friends (only the host may), and leaving, without leaving the video first. */
@Composable
private fun PlayerRoomPanel(viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val together by viewModel.together.collectAsStateWithLifecycle()
    val room = together as? TogetherState.InRoom
    LaunchedEffect(room == null) { if (room == null) nav.popPanel() }
    if (room == null) return
    val snapshot by room.session.state.collectAsStateWithLifecycle()
    val seats = seatsHere(room, viewModel)
    val entries = listOfNotNull(
        PanelEntry("reconnect", "Reconnect", icon = Icons.Default.Refresh, onClick = viewModel::reconnectRoom).takeIf { snapshot.link == LinkState.Closed },
        PanelEntry("invite", INVITE_FRIENDS, icon = Icons.Default.PersonAdd, opens = true) { nav.openPanel(TvPanel.Invite) }.takeIf { room.hosting },
        PanelEntry("leave", LEAVE_ROOM, icon = Icons.AutoMirrored.Filled.Logout) {
            nav.clearPanels()
            nav.playerOpen = false
            viewModel.leaveRoom()
        },
    )
    TvPanelList(
        focus,
        active,
        ROOM,
        entries,
        subtitle = seats.size.takeIf { it > 0 }?.let(::viewers),
        header = { Column(verticalArrangement = Arrangement.spacedBy(Tv.half)) { seats.take(MultiplexTokens.Primitive.RoomSeatsMax).forEach { SeatRow(it, photo = Tv.railItem) } } },
    )
}

@Composable
private fun LibraryPanel(panel: TvPanel.LibraryOptions, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val source = panel.source
    val pins by viewModel.pinnedLibraries.collectAsStateWithLifecycle()
    val pin = source.pin
    val entries = buildList {
        add(PanelEntry("open", "Open", icon = Icons.Default.PlayArrow) { nav.push(libraryPage(source)) })
        if (pin != null) {
            val pinned = pins.isPinned(pin.identity)
            add(PanelEntry("pin", if (pinned) "Unpin from Menu" else "Pin to Menu", icon = Icons.Default.PushPin, busy = pins.isSaving(pin.identity)) { viewModel.togglePinnedLibrary(source) })
        }
    }
    TvPanelList(focus, active, source.title, entries, subtitle = source.place)
}

// Text to read rather than choose from

@Composable
private fun InfoPanel(panel: TvPanel.Info, viewModel: AppViewModel, focus: TvFocus, active: Boolean) {
    val (server, listed) = panel
    val details by remember(panel) { viewModel.catalog.details(server, listed) }.collectAsStateWithLifecycle()
    var loading by remember(panel) { mutableStateOf(true) }
    LaunchedEffect(panel) {
        viewModel.loadDetails(server, listed)
        loading = false
    }
    val versions = MediaReport.of(details.item)
    val ready = versions.any { version -> version.parts.any { it.streams.isNotEmpty() } }
    if (loading && !ready) return TvPanelList(focus, active, ItemAction.GetInfo.label, emptyList(), subtitle = MediaFacts.title(details.item), waiting = "Loading media info")
    TvTextPanel(ItemAction.GetInfo.label, focus, active) {
        if (versions.isEmpty()) item { Paragraph(details.error?.message ?: "No media information is available for this item.") }
        versions.forEach { version ->
            item { Heading(version.label) }
            version.rows.forEach { row -> item { Fact(row.label, row.value) } }
            version.parts.forEach { part ->
                part.file?.let { file -> item { Fact("File", file) } }
                part.rows.forEach { row -> item { Fact(row.label, row.value) } }
                part.streams.forEach { stream ->
                    item { Heading("${stream.kind.name}: ${stream.title}") }
                    stream.rows.forEach { row -> item { Fact(row.label, row.value) } }
                }
            }
        }
    }
}

/** A panel that is read: up and down scroll it. */
@Composable
internal fun TvTextPanel(title: String, focus: TvFocus, active: Boolean, content: LazyListScope.() -> Unit) {
    val state = rememberLazyListState()
    val scope = rememberCoroutineScope()
    val step = with(LocalDensity.current) { (Multiplex.viewport.height / 4).toPx() }
    TvPanelFrame {
        TvFocusScope(
            focus,
            listOf(FocusRow("text", listOf("text"))),
            active,
            onKey = { event ->
                val by = when (event.key) {
                    Key.DirectionDown -> step
                    Key.DirectionUp -> -step
                    else -> return@TvFocusScope false
                }
                if (event.type == KeyEventType.KeyDown) scope.launch { state.animateScrollBy(by) }
                true
            },
        ) {
            LazyColumn(
                Modifier.fillMaxSize().focusSpot("text", "text").focusable(),
                state,
                contentPadding = PaddingValues(horizontal = Tv.gap + Tv.gap - Tv.quarter, vertical = Tv.safeY * 2),
                verticalArrangement = Arrangement.spacedBy(Tv.half),
            ) {
                item { Text(title, Modifier.padding(bottom = Tv.half).semantics { heading() }, style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary) }
                content()
            }
        }
    }
}

@Composable
internal fun Paragraph(text: String) = Text(text, style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textPrimary)

@Composable
private fun Heading(text: String) =
    Text(text, Modifier.padding(top = Tv.gap).semantics { heading() }, style = MaterialTheme.typography.titleSmall, color = Multiplex.palette.textPrimary)

@Composable
private fun Fact(label: String, value: String) {
    Column(Modifier.fillMaxWidth()) {
        Text(label, style = MaterialTheme.typography.labelMedium, color = Multiplex.palette.textSecondary)
        Text(value, style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textPrimary)
    }
}
