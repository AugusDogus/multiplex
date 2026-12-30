package gg.multiplex.android.ui.screens

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material.icons.filled.Check
import androidx.compose.material3.HorizontalDivider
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
import androidx.compose.ui.draw.clip
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import gg.multiplex.android.playback.TrackChoice
import gg.multiplex.android.playback.TrackMenu
import gg.multiplex.android.playback.TrackRequest
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.playback.PlaybackQuality

/** The playback settings and what each is set to. A null value leaves its row out. */
data class PlayerSettings(
    /** Null for live streams and copies on this device, which play as they are. */
    val quality: PlaybackQuality?,
    /** Null in a room, where SyncPlay owns the rate. */
    val speed: Double?,
    val tracks: TrackMenu,
    /** Null where nothing follows by itself: for live streams, and in a room that plays a film. */
    val autoPlay: Boolean?,
    /** What the selected subtitle costs, when it is worth knowing. */
    val subtitleLoss: String? = null,
) {
    /** Each row's label and current value, top to bottom. */
    val rows: List<Pair<SettingsPane, String>>
        get() = listOfNotNull(
            quality?.let { SettingsPane.Quality to qualityLabel(it) },
            speed?.let { SettingsPane.Speed to speedLabel(it) },
            tracks.audio.takeIf { it.isNotEmpty() }?.let { audio -> SettingsPane.Audio to (audio.firstOrNull { it.selected }?.label ?: "Default") },
            SettingsPane.Subtitles to (tracks.subtitles.firstOrNull { it.selected }?.label ?: NO_SUBTITLES),
        )

    /** Whether opening [pane] offers a choice. */
    fun opens(pane: SettingsPane): Boolean = when (pane) {
        SettingsPane.Quality, SettingsPane.Speed -> true
        SettingsPane.Audio -> tracks.audio.size > 1
        SettingsPane.Subtitles -> tracks.subtitles.isNotEmpty()
    }
}

enum class SettingsPane(val label: String) {
    Quality("Quality"),
    Speed("Playback Speed"),
    Audio("Audio Stream"),
    Subtitles("Subtitles"),
}

const val NO_SUBTITLES = "None"
const val AUTO_PLAY = "Auto Play"

internal val PanelWidth = 300.dp
private val RowHeight = 44.dp
private val Glyph = 20.dp

/**
 * One menu over the video: every setting with its value, each opening its choices in place. It is
 * drawn in the player rather than as a window of its own, which would bring the system bars back.
 */
@Composable
internal fun PlayerSettingsPanel(
    settings: PlayerSettings,
    onQuality: (PlaybackQuality) -> Unit,
    onSpeed: (Double) -> Unit,
    onTrack: (TrackRequest) -> Unit,
    onSubtitlesOff: () -> Unit,
    onAutoPlay: (Boolean) -> Unit,
    onDismiss: () -> Unit,
    modifier: Modifier = Modifier,
) {
    var pane by remember { mutableStateOf<SettingsPane?>(null) }
    val palette = Multiplex.palette
    val back = { if (pane == null) onDismiss() else pane = null }
    BackHandler(onBack = back)
    Column(
        modifier
            .width(PanelWidth)
            .clip(Multiplex.sheetShape)
            .background(palette.surface2)
            // Touches in the gaps between rows belong to the panel, not the video under it.
            .pointerInput(Unit) { awaitPointerEventScope { while (true) awaitPointerEvent() } }
            .verticalScroll(rememberScrollState())
            .padding(vertical = Multiplex.spacing.quarter),
    ) {
        when (val open = pane) {
            null -> {
                settings.rows.forEach { (row, value) ->
                    ValueRow(row.label, value, opens = settings.opens(row)) { pane = row }
                    if (row == SettingsPane.Subtitles) settings.subtitleLoss?.let { Note(it) }
                }
                settings.autoPlay?.let { enabled ->
                    HorizontalDivider(color = palette.surface4)
                    Row(
                        Modifier.fillMaxWidth().toggleable(enabled, role = Role.Switch, onValueChange = onAutoPlay).heightIn(min = RowHeight).padding(horizontal = Multiplex.spacing.gutter),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        Text(AUTO_PLAY, style = MaterialTheme.typography.bodyLarge, color = palette.textPrimary, modifier = Modifier.weight(1f))
                        Switch(enabled, onCheckedChange = null)
                    }
                }
            }
            else -> {
                PaneHeading(open.label, back)
                // Choosing closes the menu: the picture is the confirmation.
                when (open) {
                    SettingsPane.Quality -> PlaybackQuality.entries.forEach { Choice(it.label, it == settings.quality) { onDismiss(); onQuality(it) } }
                    SettingsPane.Speed -> PlaybackSpeeds.forEach { Choice(speedLabel(it), it == settings.speed) { onDismiss(); onSpeed(it) } }
                    SettingsPane.Audio -> settings.tracks.audio.forEach { Track(it) { onDismiss(); onTrack(it.request) } }
                    SettingsPane.Subtitles -> {
                        settings.subtitleLoss?.let { Note(it, Modifier.padding(top = Multiplex.spacing.half)) }
                        Choice(NO_SUBTITLES, settings.tracks.subtitlesOff) { onDismiss(); onSubtitlesOff() }
                        settings.tracks.subtitles.forEach { Track(it) { onDismiss(); onTrack(it.request) } }
                    }
                }
            }
        }
    }
}

@Composable
private fun ValueRow(label: String, value: String, opens: Boolean, onClick: () -> Unit) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Row(
        Modifier.fillMaxWidth().clickable(enabled = opens, role = Role.Button, onClick = onClick).heightIn(min = RowHeight).padding(horizontal = spacing.gutter),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(spacing.half),
    ) {
        Text(label, style = MaterialTheme.typography.bodyLarge, color = palette.textPrimary, maxLines = 1)
        Text(value, style = MaterialTheme.typography.bodySmall, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.End, modifier = Modifier.weight(1f))
        if (opens) Icon(Icons.AutoMirrored.Filled.KeyboardArrowRight, null, Modifier.size(Glyph), tint = palette.textSecondary)
    }
}

@Composable
private fun Note(text: String, modifier: Modifier = Modifier) {
    val spacing = Multiplex.spacing
    Text(text, modifier.padding(horizontal = spacing.gutter).padding(bottom = spacing.half), style = MaterialTheme.typography.bodySmall, color = Multiplex.palette.textSecondary)
}

@Composable
private fun PaneHeading(title: String, onBack: () -> Unit) {
    val spacing = Multiplex.spacing
    Row(
        Modifier.fillMaxWidth().clickable(role = Role.Button, onClickLabel = "Back to settings", onClick = onBack).heightIn(min = RowHeight).padding(horizontal = spacing.gutter),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(spacing.half),
    ) {
        Icon(Icons.AutoMirrored.Filled.ArrowBack, null, Modifier.size(Glyph), tint = Multiplex.palette.textSecondary)
        Text(title, style = MaterialTheme.typography.titleSmall, color = Multiplex.palette.textPrimary, modifier = Modifier.semantics { heading() })
    }
    HorizontalDivider(color = Multiplex.palette.surface4)
}

@Composable
private fun Track(choice: TrackChoice, onClick: () -> Unit) = Choice(choice.label, choice.selected, onClick)

/** The active row carries a check, so the current choice reads at a glance without relying on color alone. */
@Composable
internal fun Choice(label: String, selected: Boolean, onClick: () -> Unit) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Row(
        Modifier.fillMaxWidth().selectable(selected, role = Role.RadioButton, onClick = onClick).heightIn(min = RowHeight).padding(horizontal = spacing.gutter),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(spacing.half),
    ) {
        Box(Modifier.size(Glyph)) { if (selected) Icon(Icons.Default.Check, null, tint = palette.accent) }
        Text(label, style = MaterialTheme.typography.bodyLarge, color = if (selected) palette.textPrimary else palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}
