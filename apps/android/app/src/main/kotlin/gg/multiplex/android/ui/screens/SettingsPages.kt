package gg.multiplex.android.ui.screens

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material.icons.automirrored.filled.OpenInNew
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.LocalUriHandler
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.BuildConfig
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.MultiplexLogo
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.playback.PlaybackDefaults
import gg.multiplex.core.playback.PlaybackSetting

const val PLAYBACK = "Playback"
const val ABOUT = "About Multiplex"
const val PLAYBACK_NOTE = "For this device only. What you pick in the player is used for that video instead."
const val NOT_AFFILIATED = "Multiplex is not affiliated with or endorsed by Plex."
const val SOURCE_URL = "https://github.com/AugusDogus/multiplex"
const val PLEX_TERMS_URL = "https://www.plex.tv/about/privacy-legal/plex-terms-of-service/"
const val PLEX_PRIVACY_URL = "https://www.plex.tv/about/privacy-legal/"

val VERSION = "Version ${BuildConfig.VERSION_NAME}"

/** What every video starts with. */
@Composable
internal fun PlaybackPage(viewModel: AppViewModel) {
    val defaults by viewModel.playbackDefaults.collectAsStateWithLifecycle()
    val autoPlay by viewModel.autoPlayEnabled.collectAsStateWithLifecycle()
    var open by remember { mutableStateOf<PlaybackSetting?>(null) }
    SettingsColumn {
        Note(PLAYBACK_NOTE)
        PlaybackSetting.entries.forEach { setting -> SettingRow(setting.label, setting.value(defaults), Icons.AutoMirrored.Filled.KeyboardArrowRight) { open = setting } }
        Row(
            Modifier.fillMaxWidth().toggleable(autoPlay, role = Role.Switch, onValueChange = viewModel::setAutoPlay).heightIn(min = RowHeight).padding(horizontal = Multiplex.spacing.gutter),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            RowText(AUTO_PLAY, "Start the next episode by itself", Modifier.weight(1f))
            Switch(autoPlay, onCheckedChange = null)
        }
    }
    open?.let { setting -> ChoiceSheet(setting, defaults, onChoose = viewModel::setPlaybackDefaults) { open = null } }
}

@Composable
private fun ChoiceSheet(setting: PlaybackSetting, defaults: PlaybackDefaults, onChoose: (PlaybackDefaults) -> Unit, onDismiss: () -> Unit) {
    val choices = remember(setting, defaults) { setting.choices(defaults) }
    val spacing = Multiplex.spacing
    MultiplexSheet(onDismiss) {
        Column(Modifier.padding(start = spacing.gutter, end = spacing.gutter, bottom = spacing.half)) {
            Text(setting.label, style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary, modifier = Modifier.semantics { heading() })
            setting.detail?.let { Text(it, style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary) }
        }
        LazyColumn(state = rememberLazyListState(choices.indexOfFirst { it.selected }.coerceAtLeast(0))) {
            items(choices, key = { it.label }) { choice ->
                Choice(choice.label, choice.selected) {
                    onChoose(choice.result)
                    onDismiss()
                }
            }
        }
    }
}

/** What this app is, whose it is not, and where it comes from. */
@Composable
internal fun AboutPage() {
    val uri = LocalUriHandler.current
    val spacing = Multiplex.spacing
    SettingsColumn {
        Column(Modifier.padding(horizontal = spacing.gutter, vertical = spacing.half), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
            MultiplexLogo(LogoSize, tint = Multiplex.palette.textPrimary, contentDescription = null)
            Column {
                Text("Multiplex", style = MaterialTheme.typography.headlineMedium, color = Multiplex.palette.textPrimary)
                Text(VERSION, style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary)
            }
            Text(NOT_AFFILIATED, style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textPrimary)
        }
        SettingRow("Source Code", SOURCE_URL.removePrefix("https://"), Icons.AutoMirrored.Filled.OpenInNew) { uri.openUri(SOURCE_URL) }
        SettingRow("Plex's Terms of Service", "plex.tv", Icons.AutoMirrored.Filled.OpenInNew) { uri.openUri(PLEX_TERMS_URL) }
        SettingRow("Plex's Privacy Policy", "plex.tv", Icons.AutoMirrored.Filled.OpenInNew) { uri.openUri(PLEX_PRIVACY_URL) }
    }
}

private val RowHeight = 64.dp
private val LogoSize = 48.dp
private val Glyph = 20.dp

@Composable
private fun SettingsColumn(content: @Composable () -> Unit) = Column(
    Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(top = LocalChromePadding.current.calculateTopPadding(), bottom = bottomClearance()),
) { content() }

@Composable
private fun Note(text: String) = Text(
    text,
    Modifier.padding(horizontal = Multiplex.spacing.gutter, vertical = Multiplex.spacing.half),
    style = MaterialTheme.typography.bodyMedium,
    color = Multiplex.palette.textSecondary,
)

@Composable
private fun SettingRow(label: String, value: String, icon: ImageVector, onClick: () -> Unit) = Row(
    Modifier.fillMaxWidth().clickable(role = Role.Button, onClick = onClick).heightIn(min = RowHeight).padding(horizontal = Multiplex.spacing.gutter),
    verticalAlignment = Alignment.CenterVertically,
    horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.half),
) {
    RowText(label, value, Modifier.weight(1f))
    Icon(icon, null, Modifier.size(Glyph), tint = Multiplex.palette.textSecondary)
}

@Composable
private fun RowText(label: String, detail: String, modifier: Modifier) = Column(modifier.padding(vertical = Multiplex.spacing.half)) {
    Text(label, style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textPrimary)
    Text(detail, style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary)
}
