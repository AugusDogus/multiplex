package gg.multiplex.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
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
import androidx.compose.material.icons.automirrored.filled.Logout
import androidx.compose.material.icons.filled.AutoAwesome
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Dns
import androidx.compose.material.icons.filled.Lock
import androidx.compose.material.icons.filled.Person
import androidx.compose.material.icons.outlined.CreditCard
import androidx.compose.material.icons.outlined.Info
import androidx.compose.material.icons.outlined.PlayCircle
import androidx.compose.material.icons.outlined.Verified
import androidx.compose.material3.Button
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedSecureTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalUriHandler
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import coil3.compose.AsyncImage
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.Remote
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.Page
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.account.HomePin
import gg.multiplex.core.account.HomeUser
import gg.multiplex.core.discovery.VerifiedServer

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

/** Plex's own pages for what this app does not manage. */
private const val PLEX_PASS_URL = "https://clients.plex.tv/subscription"
private const val PLANS_URL = "https://www.plex.tv/plans/"
private const val ACCOUNT_URL = "https://app.plex.tv/desktop/#!/settings/account"
private const val BILLING_URL = "https://clients.plex.tv/users/payments"

private val RowGlyph = 20.dp
private val AccountPhoto = 48.dp
private val ProfilePhotoSize = 32.dp

/**
 * The account drawer, over whatever is on screen: who is signed in, their Plex Pass, the Plex Home
 * profiles and servers when there is more than one of either, Plex's account pages, and Sign Out.
 */
@Composable
internal fun YouSheet(home: Home, viewModel: AppViewModel, onDismiss: () -> Unit) {
    val spacing = Multiplex.spacing
    val palette = Multiplex.palette
    val user = home.session.user
    val uri = LocalUriHandler.current
    val open: (String) -> Unit = { url ->
        onDismiss()
        uri.openUri(url)
    }
    val nav = LocalNavigator.current
    val go: (Page) -> Unit = { page ->
        onDismiss()
        nav.push(page)
    }
    val profiles by viewModel.profiles.collectAsStateWithLifecycle()
    DisposableEffect(viewModel) { onDispose { viewModel.clearProfilePinError() } }
    MultiplexSheet(onDismiss) {
        Column(Modifier.imePadding().verticalScroll(rememberScrollState()).padding(bottom = spacing.half)) {
            Row(
                Modifier.fillMaxWidth().padding(start = spacing.gutter, end = spacing.gutter, bottom = spacing.half + spacing.quarter),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(spacing.half + spacing.quarter),
            ) {
                Avatar(user.title, user.thumb, AccountPhoto)
                Column {
                    Text(user.title, style = MaterialTheme.typography.titleMedium, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.semantics { heading() })
                    user.email?.let { Text(it, style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis) }
                }
            }
            DrawerRow(user.plexPassLabel, Icons.Default.AutoAwesome) { open(if (user.hasPlexPass) PLEX_PASS_URL else PLANS_URL) }
            (profiles as? Remote.Loaded)?.value?.takeIf { it.size > 1 }?.let { list ->
                Divider()
                DrawerHeading("Profiles")
                ProfileRows(home, viewModel, list)
            }
            // The app shows one server's Home at a time; with a single server there is nothing to pick.
            if (home.servers.size > 1) {
                Divider()
                DrawerHeading("Servers")
                home.servers.forEach { server ->
                    val current = server.machineIdentifier == home.server.machineIdentifier
                    DrawerRow(server.name, Icons.Default.Dns, detail = connectionLabel(server), selected = current, selectedLabel = "Current server") {
                        onDismiss()
                        viewModel.switchServer(server)
                    }
                }
            }
            Divider()
            DrawerRow(PLAYBACK, Icons.Outlined.PlayCircle) { go(Page.Playback) }
            DrawerRow(ABOUT, Icons.Outlined.Info) { go(Page.About) }
            Divider()
            DrawerRow("Plex Account", Icons.Outlined.Verified) { open(ACCOUNT_URL) }
            DrawerRow("Plex Billing", Icons.Outlined.CreditCard) { open(BILLING_URL) }
            Divider()
            DrawerRow("Sign Out", Icons.AutoMirrored.Filled.Logout) {
                onDismiss()
                viewModel.signOut()
            }
        }
    }
}

@Composable
private fun Divider() = HorizontalDivider(Modifier.padding(horizontal = Multiplex.spacing.gutter, vertical = Multiplex.spacing.quarter), color = Multiplex.palette.surface4)

@Composable
private fun DrawerHeading(title: String) {
    Text(title, style = MaterialTheme.typography.bodySmall, color = Multiplex.palette.textSecondary, modifier = Modifier.padding(horizontal = Multiplex.spacing.gutter, vertical = Multiplex.spacing.quarter).semantics { heading() })
}

@Composable
private fun DrawerRow(label: String, icon: ImageVector, detail: String? = null, selected: Boolean = false, selectedLabel: String? = null, onClick: () -> Unit) =
    DrawerRow(label, detail, onClick, leading = { Icon(icon, null, Modifier.size(RowGlyph)) }, trailing = { if (selected) Icon(Icons.Default.Check, selectedLabel, Modifier.size(RowGlyph)) })

@Composable
private fun DrawerRow(label: String, detail: String?, onClick: () -> Unit, leading: @Composable () -> Unit, trailing: @Composable () -> Unit) {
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
                detail?.let { Text(it, style = MaterialTheme.typography.bodySmall, color = palette.textSecondary) }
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
private fun ProfileRows(home: Home, viewModel: AppViewModel, profiles: List<HomeUser>) {
    val pinError by viewModel.profilePinError.collectAsStateWithLifecycle()
    var pinFor by remember { mutableStateOf<HomeUser?>(null) }
    profiles.forEach { user ->
        val current = user.uuid == home.session.user.uuid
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
