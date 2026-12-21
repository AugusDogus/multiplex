package gg.multiplex.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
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
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Lock
import androidx.compose.material.icons.filled.Person
import androidx.compose.material3.Button
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.LoadingIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedSecureTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import coil3.compose.AsyncImage
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.Remote
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.account.HomePin
import gg.multiplex.core.account.HomeUser
import gg.multiplex.core.discovery.VerifiedServer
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

@Composable
private fun sheetItemColors() = ListItemDefaults.colors(
    containerColor = Multiplex.palette.surface2,
    contentColor = Multiplex.palette.textPrimary,
    supportingContentColor = Multiplex.palette.textSecondary,
    leadingContentColor = Multiplex.palette.textPrimary,
    trailingContentColor = Multiplex.palette.textPrimary,
)

/** Server switcher: every verified server on the account (owned first), plus the signed-in account. */
@Composable
fun ServerSheet(home: Home, onPick: (VerifiedServer) -> Unit, onSignOut: () -> Unit, onDismiss: () -> Unit) {
    MultiplexSheet(onDismiss = onDismiss) {
        SheetTitle("Servers")
        ServerRows(home, onPick)
        HorizontalDivider(color = Multiplex.palette.surface4)
        SignOutItem(home, onSignOut)
        Spacer(Modifier.height(Multiplex.spacing.gutter))
    }
}

/**
 * The phone's one switcher behind the server pill: servers, Plex Home profiles and sign out in a
 * single sheet, so the top bar carries one control instead of three.
 */
@Composable
fun AccountSheet(home: Home, viewModel: AppViewModel, onPickServer: (VerifiedServer) -> Unit, onSignOut: () -> Unit, onDismiss: () -> Unit) {
    val palette = Multiplex.palette
    MultiplexSheet(onDismiss = {
        viewModel.clearProfilePinError()
        onDismiss()
    }) {
        Column(Modifier.verticalScroll(rememberScrollState())) {
            SheetTitle("Servers")
            ServerRows(home, onPickServer)
            HorizontalDivider(color = palette.surface4)
            SheetTitle("Profiles", Modifier.padding(top = Multiplex.spacing.half))
            ProfileRows(home, viewModel)
            HorizontalDivider(color = palette.surface4)
            SignOutItem(home, onSignOut)
            Spacer(Modifier.height(Multiplex.spacing.gutter))
        }
    }
}

@Composable
private fun SheetTitle(title: String, modifier: Modifier = Modifier) {
    Text(
        title,
        style = MaterialTheme.typography.titleLarge,
        color = Multiplex.palette.textPrimary,
        modifier = modifier.padding(horizontal = Multiplex.spacing.gutter).semantics { heading() },
    )
}

@Composable
private fun ServerRows(home: Home, onPick: (VerifiedServer) -> Unit) {
    val colors = sheetItemColors()
    home.servers.forEach { server ->
        val current = server.machineIdentifier == home.server.machineIdentifier
        ListItem(
            onClick = { onPick(server) },
            supportingContent = { Text(connectionLabel(server)) },
            trailingContent = if (current) {
                { Icon(Icons.Default.Check, "Current server") }
            } else {
                null
            },
            colors = colors,
        ) { Text(server.name) }
    }
}

@Composable
private fun SignOutItem(home: Home, onSignOut: () -> Unit) {
    ListItem(
        onClick = onSignOut,
        supportingContent = { Text("Signed in as ${home.session.user.title}") },
        leadingContent = { Icon(Icons.AutoMirrored.Filled.Logout, null) },
        colors = sheetItemColors(),
    ) { Text("Sign out") }
}

/** Round avatar from a plex.tv thumb URL, or a person glyph. */
@Composable
fun Avatar(thumb: String?, modifier: Modifier = Modifier) {
    val size = Multiplex.viewport.vh(MultiplexTokens.Primitive.RoomAvatarVh)
    Box(modifier.size(size).clip(CircleShape).background(Multiplex.palette.surface4), contentAlignment = Alignment.Center) {
        if (thumb != null) {
            AsyncImage(model = thumb, contentDescription = null, contentScale = ContentScale.Crop, modifier = Modifier.matchParentSize())
        } else {
            Icon(Icons.Default.Person, null, tint = Multiplex.palette.textSecondary)
        }
    }
}

/**
 * Plex Home profile switcher. Protected profiles ask for their 4-digit PIN inline; a refused PIN
 * shows under the field and the current profile stays signed in. Switching reloads every screen
 * with that profile's own token, servers and watch state.
 */
@Composable
fun ProfileSheet(home: Home, viewModel: AppViewModel, onSignOut: () -> Unit, onDismiss: () -> Unit) {
    MultiplexSheet(onDismiss = {
        viewModel.clearProfilePinError()
        onDismiss()
    }) {
        SheetTitle("Profiles")
        ProfileRows(home, viewModel)
        HorizontalDivider(color = Multiplex.palette.surface4)
        SignOutItem(home, onSignOut)
        Spacer(Modifier.height(Multiplex.spacing.gutter))
    }
}

@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
private fun ProfileRows(home: Home, viewModel: AppViewModel) {
    val profiles by viewModel.profiles.collectAsStateWithLifecycle()
    val pinError by viewModel.profilePinError.collectAsStateWithLifecycle()
    var pinFor by remember { mutableStateOf<HomeUser?>(null) }
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val colors = sheetItemColors()
    LaunchedEffect(Unit) { viewModel.loadProfiles() }

    when (val p = profiles) {
        Remote.Idle, Remote.Loading -> Box(Modifier.fillMaxWidth().padding(spacing.gutter), contentAlignment = Alignment.Center) { LoadingIndicator() }
        is Remote.Failed -> Row(Modifier.padding(horizontal = spacing.gutter), verticalAlignment = Alignment.CenterVertically) {
            Text(p.error.message, style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary, modifier = Modifier.weight(1f))
            TextButton(onClick = viewModel::loadProfiles) { Text("Retry") }
        }
        is Remote.Loaded -> p.value.forEach { user ->
            val current = user.uuid == home.session.user.uuid
            ListItem(
                onClick = {
                    when {
                        current -> Unit
                        user.pinProtected -> pinFor = user
                        else -> viewModel.switchProfile(user, null)
                    }
                },
                leadingContent = { Avatar(user.thumb) },
                supportingContent = { Text(profileLabel(user)) },
                trailingContent = when {
                    current -> {
                        { Icon(Icons.Default.Check, "Current profile") }
                    }
                    user.pinProtected -> {
                        { Icon(Icons.Default.Lock, "PIN protected") }
                    }
                    else -> null
                },
                colors = colors,
            ) { Text(user.title) }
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
}

@Composable
private fun PinEntry(user: HomeUser, error: String?, onSubmit: (String) -> Unit, onCancel: () -> Unit) {
    val pin = remember(user.uuid) { TextFieldState() }
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val valid = HomePin.parse(pin.text.toString()) != null
    Column(Modifier.padding(horizontal = spacing.gutter, vertical = spacing.quarter), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
        OutlinedSecureTextField(
            state = pin,
            label = { Text("PIN for ${user.title}") },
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
            modifier = Modifier.fillMaxWidth(),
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
