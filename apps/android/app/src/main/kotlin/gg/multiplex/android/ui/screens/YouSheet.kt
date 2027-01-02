package gg.multiplex.android.ui.screens

import android.os.Build
import android.view.WindowManager
import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.FiniteAnimationSpec
import androidx.compose.animation.core.VectorConverter
import androidx.compose.animation.core.snap
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.text.input.InputTransformation
import androidx.compose.foundation.text.input.KeyboardActionHandler
import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.foundation.text.input.maxLengthReject
import androidx.compose.foundation.text.input.then
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material.icons.automirrored.filled.Logout
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Dns
import androidx.compose.material.icons.filled.Lock
import androidx.compose.material.icons.filled.Person
import androidx.compose.material.icons.outlined.People
import androidx.compose.material.icons.outlined.Settings
import androidx.compose.material3.Button
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedSecureTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.layout.layout
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import coil3.compose.AsyncImage
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.Remote
import gg.multiplex.android.ui.ACCOUNT
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.primitives.SkeletonLine
import gg.multiplex.android.ui.primitives.TABLET_WIDTH
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.account.HomePin
import gg.multiplex.core.account.HomeUser
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.playback.PlaybackSetting
import gg.multiplex.tokens.MultiplexTokens

/** "Owned · Local", "Shared · Remote", "Shared · Relay". */
fun connectionLabel(server: VerifiedServer): String = listOf(
    if (server.owned) "Owned" else "Shared",
    when {
        server.relay -> "Relay"
        server.local -> "Local"
        else -> "Remote"
    },
).joinToString(" · ")

/** "Admin", "Managed · PIN", ... for a Plex Home profile row. */
fun profileLabel(user: HomeUser): String = listOfNotNull(
    when {
        user.admin -> "Admin"
        user.guest -> "Guest"
        user.restricted -> "Managed"
        else -> "Member"
    },
    "PIN".takeIf { user.pinProtected },
).joinToString(" · ")

private val RowGlyph = 20.dp
private val AccountPhoto = 48.dp
private val ProfilePhotoSize = 32.dp

const val SWITCH_PROFILE = "Switch Profile"
const val SERVER = "Server"

const val SIGN_OUT = "Sign Out"

/** What the account drawer shows: itself, or something opened from it. [up] is where its way back leads. */
internal sealed interface Drawer {
    val title: String
    val up: Drawer?

    data object Account : Drawer {
        override val title = ACCOUNT
        override val up = null
    }

    data object Profiles : Drawer {
        override val title = SWITCH_PROFILE
        override val up = Account
    }

    data object Servers : Drawer {
        override val title = SERVER
        override val up = Account
    }

    data object Settings : Drawer {
        override val title = SETTINGS
        override val up = Account
    }

    data object Playback : Drawer {
        override val title = PLAYBACK
        override val up = Settings
    }

    data class Choices(val setting: PlaybackSetting) : Drawer {
        override val title = setting.label
        override val up = Playback
    }

    data object About : Drawer {
        override val title = ABOUT
        override val up = Settings
    }

    data object SignOut : Drawer {
        override val title = "$SIGN_OUT?"
        override val up = Account
    }
}

/** The most the drawer takes: this share of the window, or this much of a low one. */
private const val DRAWER_FRACTION = 0.5f
private val TallestDrawer = 420.dp

/** The sheet of the drawer. A keyboard moves it up. */
@Composable
private fun DrawerSheet(onDismiss: () -> Unit, content: @Composable () -> Unit) =
    MultiplexSheet(onDismiss) { DrawerFrame(Modifier.imePadding(), content) }

/**
 * Opens as tall as the page in it needs. A page that needs more makes it grow, as far as it can, and
 * it stays like that: nothing that opens or goes back in it makes it smaller while it is there.
 */
@Composable
internal fun DrawerFrame(modifier: Modifier = Modifier, content: @Composable () -> Unit) {
    val most = with(LocalDensity.current) { maxOf(Multiplex.viewport.height * DRAWER_FRACTION, TallestDrawer).roundToPx() }
    var tallest by remember(most) { mutableIntStateOf(0) }
    val height = remember(most) { Animatable(0, Int.VectorConverter) }
    val grow: FiniteAnimationSpec<Int> = if (Multiplex.env.reducedMotion) snap() else tween(MultiplexTokens.Motion.SheetMs, easing = MultiplexTokens.Motion.Easing)
    LaunchedEffect(tallest) { if (height.value == 0) height.snapTo(tallest) else height.animateTo(tallest, grow) }
    Box(
        modifier.clipToBounds().layout { page, room ->
            val placed = page.measure(room.copy(minHeight = 0, maxHeight = minOf(most, room.maxHeight)))
            // The first page is there at its full height at once.
            val shown = if (height.value == 0) placed.height else minOf(height.value, room.maxHeight)
            layout(placed.width, shown) { placed.place(0, 0) }
        }.onSizeChanged { tallest = maxOf(tallest, it.height) },
    ) { content() }
}

/**
 * The account drawer, over whatever is on screen: who is signed in and their plan, the way to the
 * other profiles and servers when there are any, Settings and Sign Out. All of them open inside it.
 * Without [home] no server has answered yet, and [user] may not be known.
 */
@Composable
internal fun YouSheet(open: Drawer, user: PlexUser?, home: Home?, viewModel: AppViewModel, onDismiss: () -> Unit) {
    val nav = LocalNavigator.current
    val loaded by viewModel.profiles.collectAsStateWithLifecycle()
    val profiles = (loaded as? Remote.Loaded)?.value.orEmpty()
    DisposableEffect(viewModel) { onDispose { viewModel.clearProfilePinError() } }
    val fade = Multiplex.fadeSpec()
    DrawerSheet(onDismiss) {
        val back = { nav.drawer = open.up }
        BackHandler(enabled = open.up != null, onBack = back)
        // The frame has the size, so the pages only fade.
        AnimatedContent(open, transitionSpec = { (fadeIn(fade) togetherWith fadeOut(fade)).using(null) }, label = "drawer") { shown ->
            when (shown) {
                Drawer.Account -> AccountDrawer(
                    user,
                    profiles = if (home == null) 0 else profiles.size,
                    server = home?.server?.name?.takeIf { home.servers.size > 1 },
                ) { nav.drawer = it }
                Drawer.Profiles -> DrawerList(shown.title, back) { ProfileRows(user?.uuid, viewModel, profiles) }
                Drawer.Servers -> DrawerList(shown.title, back) {
                    if (home != null) ServerRows(home.servers, home.server) { server ->
                        onDismiss()
                        viewModel.switchServer(server)
                    }
                }
                Drawer.Settings -> DrawerList(shown.title, back) { SettingsRows(user) { nav.drawer = it } }
                Drawer.Playback -> DrawerList(shown.title, back) { PlaybackRows(viewModel) { nav.drawer = Drawer.Choices(it) } }
                is Drawer.Choices -> DrawerPage(shown.title, back) { ChoiceRows(shown.setting, viewModel, onChosen = back) }
                Drawer.About -> DrawerList(shown.title, back) { AboutRows() }
                Drawer.SignOut -> SignOutQuestion(user?.uuid, viewModel, back) {
                    onDismiss()
                    viewModel.signOut()
                }
            }
        }
    }
}

/** The drawer's profiles alone, for a viewer whose server cannot be opened. [current] is the one signed in. */
@Composable
internal fun ProfileSheet(current: String?, viewModel: AppViewModel, profiles: List<HomeUser>, onDismiss: () -> Unit) {
    DisposableEffect(viewModel) { onDispose { viewModel.clearProfilePinError() } }
    DrawerSheet(onDismiss) { DrawerList(SWITCH_PROFILE, onDismiss) { ProfileRows(current, viewModel, profiles) } }
}

/** The drawer's question before signing out alone, for the same viewer. */
@Composable
internal fun SignOutSheet(profile: String?, viewModel: AppViewModel, onDismiss: () -> Unit) =
    DrawerSheet(onDismiss) { SignOutQuestion(profile, viewModel, onDismiss, viewModel::signOut) }

/** What becomes of [downloads] titles, finished or not, on this [device]. They belong to the profile that wanted them, and nobody else sees them. */
internal fun downloadsStay(downloads: Int, device: String): String? = when (downloads) {
    0 -> null
    1 -> "Your download stays on this $device, hidden until you sign back in."
    else -> "Your $downloads downloads stay on this $device, hidden until you sign back in."
}

/** What the viewer calls what they hold. Its whole screen tells: a tablet's window can be as narrow as a phone's. */
@Composable
private fun deviceWord(): String {
    val context = LocalContext.current
    val window = LocalConfiguration.current.smallestScreenWidthDp
    val least = remember(context, window) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return@remember window.toFloat()
        val screen = context.getSystemService(WindowManager::class.java).maximumWindowMetrics.bounds
        minOf(screen.width(), screen.height()) / context.resources.displayMetrics.density
    }
    return if (least < TABLET_WIDTH.value) "phone" else "tablet"
}

/** Asks before signing out of [profile]. */
@Composable
private fun SignOutQuestion(profile: String?, viewModel: AppViewModel, onBack: () -> Unit, onSignOut: () -> Unit) {
    val states by viewModel.downloads.collectAsStateWithLifecycle()
    SignOutQuestion(states.keys.count { it.profileUuid == profile }, onBack, onSignOut)
}

/** The buttons follow the title, away from the row at the bottom that led here, so that a second press there does not sign out. */
@Composable
internal fun SignOutQuestion(downloads: Int, onBack: () -> Unit, onSignOut: () -> Unit) {
    val spacing = Multiplex.spacing
    DrawerPage("$SIGN_OUT?", onBack) {
        Column(Modifier.weight(1f, fill = false).verticalScroll(rememberScrollState()).padding(horizontal = spacing.gutter).padding(top = spacing.half, bottom = spacing.gutter), Arrangement.spacedBy(spacing.gutter)) {
            downloadsStay(downloads, deviceWord())?.let { Text(it, style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textPrimary) }
            Row(horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                OutlinedButton(onClick = onBack, Modifier.weight(1f)) { Text("Cancel") }
                Button(onClick = onSignOut, Modifier.weight(1f)) { Text(SIGN_OUT) }
            }
        }
    }
}

/** The drawer itself. [server] is the open one, when there is another to choose. */
@Composable
internal fun AccountDrawer(user: PlexUser?, profiles: Int, server: String?, onOpen: (Drawer) -> Unit) {
    val spacing = Multiplex.spacing
    val palette = Multiplex.palette
    val type = MaterialTheme.typography
    Column(Modifier.verticalScroll(rememberScrollState()).padding(start = spacing.gutter, end = spacing.gutter, bottom = spacing.gutter), Arrangement.spacedBy(spacing.half + spacing.quarter)) {
        Column(verticalArrangement = Arrangement.spacedBy(spacing.gutter)) {
            Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(spacing.half + spacing.quarter), Alignment.CenterVertically) {
                Avatar(user?.title.orEmpty(), user?.thumb, AccountPhoto)
                Column(Modifier.weight(1f)) {
                    if (user == null) SkeletonLine(type.titleLarge, Modifier.fillMaxWidth(NAME_WIDTH))
                    else Text(user.title, style = type.titleLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.semantics { heading() })
                    if (user?.hasPlexPass == true) Text(user.plexPassLabel, style = type.bodyMedium, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
                }
            }
            RowGroup {
                if (profiles > 1) GroupRow(SWITCH_PROFILE, Icons.Outlined.People, "$profiles profiles", { onOpen(Drawer.Profiles) })
                if (server != null) GroupRow(SERVER, Icons.Default.Dns, server, { onOpen(Drawer.Servers) })
                GroupRow(SETTINGS, Icons.Outlined.Settings, null, { onOpen(Drawer.Settings) }, isLast = true)
            }
        }
        RowGroup { GroupRow(SIGN_OUT, Icons.AutoMirrored.Filled.Logout, null, { onOpen(Drawer.SignOut) }, opens = false, isLast = true) }
    }
}

private const val NAME_WIDTH = 0.5f

/** Rows that belong together, on a ground of their own. */
@Composable
private fun RowGroup(content: @Composable ColumnScope.() -> Unit) = Column(Modifier.fillMaxWidth().clip(Multiplex.sheetShape).background(Multiplex.palette.surface3), content = content)

@Composable
private fun GroupRow(label: String, icon: ImageVector, value: String?, onClick: () -> Unit, opens: Boolean = true, isLast: Boolean = false) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Row(
        Modifier.fillMaxWidth().clickable(role = Role.Button, onClick = onClick).heightIn(min = SheetRowHeight).padding(horizontal = spacing.half + spacing.quarter, vertical = spacing.quarter),
        Arrangement.spacedBy(spacing.half + spacing.quarter),
        Alignment.CenterVertically,
    ) {
        Icon(icon, null, Modifier.size(RowGlyph), tint = palette.textPrimary)
        // The label is always whole. What does not fit of the value is cut.
        Text(label, style = MaterialTheme.typography.bodyLarge, color = palette.textPrimary, maxLines = 1)
        Text(value.orEmpty(), Modifier.weight(1f), style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary, textAlign = TextAlign.End, maxLines = 1, overflow = TextOverflow.Ellipsis)
        if (opens) Icon(Icons.AutoMirrored.Filled.KeyboardArrowRight, null, Modifier.size(RowGlyph), tint = palette.textSecondary)
    }
    if (!isLast) HorizontalDivider(color = palette.surface4)
}

/** One of the drawer's lists, under its name and the way back. What is longer than the drawer can be scrolls. */
@Composable
internal fun DrawerList(title: String, onBack: () -> Unit, rows: @Composable () -> Unit) = DrawerPage(title, onBack) {
    Column(Modifier.weight(1f, fill = false).verticalScroll(rememberScrollState()).padding(bottom = Multiplex.spacing.half)) { rows() }
}

@Composable
private fun DrawerPage(title: String, onBack: () -> Unit, content: @Composable ColumnScope.() -> Unit) {
    val spacing = Multiplex.spacing
    Column {
        Row(Modifier.padding(start = (spacing.gutter - (MenuTarget - BackGlyph) / 2).coerceAtLeast(0.dp), end = spacing.gutter), verticalAlignment = Alignment.CenterVertically) {
            IconButton(onClick = onBack) { Icon(Icons.AutoMirrored.Filled.ArrowBack, "Back", Modifier.size(BackGlyph)) }
            Text(title, Modifier.semantics { heading() }, style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary)
        }
        content()
    }
}

private val BackGlyph = 24.dp

@Composable
internal fun ServerRows(servers: List<VerifiedServer>, current: VerifiedServer, onSwitch: (VerifiedServer) -> Unit) = servers.forEach { server ->
    val open = server.machineIdentifier == current.machineIdentifier
    DrawerRow(
        server.name,
        connectionLabel(server),
        onClick = { onSwitch(server) },
        leading = { Icon(Icons.Default.Dns, null, Modifier.size(RowGlyph)) },
        trailing = { if (open) Icon(Icons.Default.Check, "Current server", Modifier.size(RowGlyph)) },
    )
}

@Composable
private fun DrawerRow(label: String, detail: String, onClick: () -> Unit, leading: @Composable () -> Unit, trailing: @Composable () -> Unit) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Row(
        Modifier.fillMaxWidth().clickable(role = Role.Button, onClick = onClick).heightIn(min = SheetRowHeight).padding(horizontal = spacing.gutter, vertical = spacing.quarter),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(spacing.half + spacing.quarter),
    ) {
        CompositionLocalProvider(LocalContentColor provides palette.textPrimary) {
            leading()
            Column(Modifier.weight(1f)) {
                Text(label, style = MaterialTheme.typography.bodyLarge, maxLines = 1, overflow = TextOverflow.Ellipsis)
                Text(detail, style = MaterialTheme.typography.bodySmall, color = palette.textSecondary)
            }
            trailing()
        }
    }
}

/** `VS` for Viewer Sam, `A` for alex. */
fun initials(name: String): String = name.split(' ').mapNotNull { it.firstOrNull() }.take(2).joinToString("").uppercase()

/**
 * A person's round photo over their initials, so a missing, loading or broken photo still shows
 * who it is. Decorative: the name is always beside it.
 */
@Composable
internal fun Avatar(name: String, photo: String?, size: Dp, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val letters = initials(name.trim())
    Box(modifier.size(size).clip(CircleShape).background(palette.surface4).clearAndSetSemantics {}, contentAlignment = Alignment.Center) {
        if (letters.isNotEmpty()) {
            Text(letters, style = if (size < SMALL_PHOTO) MaterialTheme.typography.labelSmall else MaterialTheme.typography.titleSmall, color = palette.textPrimary, maxLines = 1, softWrap = false)
        } else {
            Icon(Icons.Default.Person, null, tint = palette.textSecondary)
        }
        // plex.tv gives whole addresses; the local emulator gives paths on itself.
        val address = if (photo?.startsWith("/") == true) LocalPhotoOrigin.current + photo else photo
        if (address != null) AsyncImage(model = address, contentDescription = null, contentScale = ContentScale.Crop, modifier = Modifier.matchParentSize())
    }
}

/** Where a photo given as a path lives. */
internal val LocalPhotoOrigin = staticCompositionLocalOf { "" }

/** Below this, initials need the smallest type to fit their disc. */
private val SMALL_PHOTO = 34.dp

/** A protected profile asks for its 4-digit PIN in place; a refused one shows why, and nobody is signed out. */
@Composable
private fun ProfileRows(signedIn: String?, viewModel: AppViewModel, profiles: List<HomeUser>) {
    val pinError by viewModel.profilePinError.collectAsStateWithLifecycle()
    var pinFor by remember { mutableStateOf<HomeUser?>(null) }
    profiles.forEach { user ->
        val current = user.uuid == signedIn
        DrawerRow(
            user.title,
            profileLabel(user),
            onClick = {
                when {
                    current -> Unit
                    user.pinProtected -> pinFor = user
                    else -> viewModel.switchProfile(user, null)
                }
            },
            leading = { Avatar(user.title, user.thumb, ProfilePhotoSize) },
            trailing = {
                if (current) Icon(Icons.Default.Check, "Current profile", Modifier.size(RowGlyph)) else if (user.pinProtected) Icon(Icons.Default.Lock, "PIN protected", Modifier.size(RowGlyph))
            },
        )
        if (pinFor?.uuid == user.uuid) {
            PinEntry(
                user = user,
                error = pinError?.takeIf { it.userUuid == user.uuid }?.message,
                onSubmit = { pin -> viewModel.switchProfile(user, pin) },
                onCancel = {
                    pinFor = null
                    viewModel.clearProfilePinError()
                },
            )
        }
    }
}

@Composable
private fun PinEntry(user: HomeUser, error: String?, onSubmit: (String) -> Unit, onCancel: () -> Unit) {
    val pin = remember(user.uuid) { TextFieldState() }
    val focus = remember { FocusRequester() }
    LaunchedEffect(user.uuid) { focus.requestFocus() }
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val valid = HomePin.parse(pin.text.toString()) != null
    Column(Modifier.padding(horizontal = spacing.gutter, vertical = spacing.quarter), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
        OutlinedSecureTextField(
            state = pin,
            label = { Text("Enter PIN for ${user.title}") },
            isError = error != null,
            supportingText = error?.let { message -> { Text(message) } },
            inputTransformation = PinDigits.then(InputTransformation.maxLengthReject(PIN_DIGITS)),
            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.NumberPassword, imeAction = ImeAction.Done),
            onKeyboardAction = KeyboardActionHandler { if (valid) onSubmit(pin.text.toString()) },
            colors = OutlinedTextFieldDefaults.colors(
                focusedTextColor = palette.textPrimary,
                unfocusedTextColor = palette.textPrimary,
                focusedBorderColor = palette.accent,
                unfocusedBorderColor = palette.surface4,
                focusedLabelColor = palette.textPrimary,
                unfocusedLabelColor = palette.textSecondary,
                cursorColor = palette.accent,
            ),
            modifier = Modifier.fillMaxWidth().focusRequester(focus),
        )
        Row(horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
            Button(onClick = { onSubmit(pin.text.toString()) }, enabled = valid) { Text("Switch") }
            TextButton(onClick = onCancel) { Text("Cancel") }
        }
    }
}

private const val PIN_DIGITS = 4

/** Plex Home PINs are digits only; any other edit is rejected as typed. */
private val PinDigits = InputTransformation {
    if (!asCharSequence().all { it in '0'..'9' }) revertAllChanges()
}
