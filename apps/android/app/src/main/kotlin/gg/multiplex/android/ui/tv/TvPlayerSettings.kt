package gg.multiplex.android.ui.tv

import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.platform.LocalConfiguration
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.WatchTogether
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.playback.TrackMenu
import gg.multiplex.android.ui.screens.AUTO_PLAY
import gg.multiplex.android.ui.screens.NO_SUBTITLES
import gg.multiplex.android.ui.screens.PLAYBACK
import gg.multiplex.android.ui.screens.PLAYBACK_NOTE
import gg.multiplex.android.ui.screens.PlaybackSpeeds
import gg.multiplex.android.ui.screens.PlayerSettings
import gg.multiplex.android.ui.screens.SettingsPane
import gg.multiplex.android.ui.screens.speedLabel
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.PlaybackSetting
import gg.multiplex.core.playback.SubtitleLoss

/** The player's settings in the order every TV client lists them, under the names they share. */
internal val TvSettings: List<Pair<SettingsPane, String>> = listOf(
    SettingsPane.Quality to "Quality",
    SettingsPane.Subtitles to "Subtitles",
    SettingsPane.Audio to "Audio",
    SettingsPane.Speed to "Speed",
)

private fun nameOf(pane: SettingsPane): String = TvSettings.first { it.first == pane }.second

/** What can be changed about what is playing now. */
@Composable
private fun playerSettings(viewModel: AppViewModel): PlayerSettings? {
    val status by viewModel.engine.status.collectAsStateWithLifecycle()
    val together by viewModel.together.collectAsStateWithLifecycle()
    val details by viewModel.playing.collectAsStateWithLifecycle()
    val video by viewModel.videoPlayback.collectAsStateWithLifecycle()
    val raw by viewModel.engine.tracks.collectAsStateWithLifecycle()
    val quality by viewModel.quality.collectAsStateWithLifecycle()
    val autoPlay by viewModel.autoPlayEnabled.collectAsStateWithLifecycle()
    val now = status as? PlaybackStatus.Active ?: return null
    val key = now.nowPlaying.ratingKey
    val item = details?.item?.takeIf { it.ratingKey == key }
    val playing = video?.takeIf { it.item.ratingKey == key }
    val transport = playing?.transport
    val tracks = remember(raw, item, transport) { TrackMenu.of(item?.firstPart, raw, transport) }
    val personal = !now.nowPlaying.live && !WatchTogether.syncs(together, key)
    return PlayerSettings(
        quality = quality.takeIf { !now.nowPlaying.live && !now.nowPlaying.local },
        speed = now.rate.toDouble().takeIf { personal },
        tracks = tracks,
        autoPlay = autoPlay.takeIf { personal || item?.type == "episode" },
        subtitleLoss = playing?.let { SubtitleLoss.of(it.entry.intent, it.item, LocalConfiguration.current.isScreenHdr) },
    )
}

@Composable
internal fun PlayerSettingsPanel(viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val settings = playerSettings(viewModel) ?: return
    val values = settings.rows.toMap()
    val entries = TvSettings.mapNotNull { (pane, name) ->
        val value = values[pane] ?: return@mapNotNull null
        val opens = settings.opens(pane)
        PanelEntry(pane.name, name, value = value, opens = opens, enabled = opens, note = settings.subtitleLoss.takeIf { pane == SettingsPane.Subtitles }) { nav.openPanel(TvPanel.PlayerSetting(pane)) }
    } + listOfNotNull(settings.autoPlay?.let { on -> PanelEntry("auto-play", AUTO_PLAY, value = if (on) "On" else "Off") { viewModel.setAutoPlay(!on) } })
    TvPanelList(focus, active, "Settings", entries)
}

/** One setting's choices. Choosing closes the panel: the picture is the confirmation. */
@Composable
internal fun PlayerSettingPanel(pane: SettingsPane, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val settings = playerSettings(viewModel) ?: return
    fun choice(key: String, label: String, on: Boolean, choose: () -> Unit) = PanelEntry(key, label, checked = on) {
        nav.clearPanels()
        choose()
    }
    val entries = when (pane) {
        SettingsPane.Quality -> PlaybackQuality.entries.map { choice(it.name, it.label, it == settings.quality) { viewModel.setQuality(it) } }
        SettingsPane.Speed -> PlaybackSpeeds.map { choice(it.toString(), speedLabel(it), it == settings.speed) { viewModel.setSpeed(it) } }
        SettingsPane.Audio -> settings.tracks.audio.mapIndexed { index, track -> choice("audio:$index", track.label, track.selected) { viewModel.selectTrack(track.request) } }
        SettingsPane.Subtitles -> listOf(choice("off", NO_SUBTITLES, settings.tracks.subtitlesOff, viewModel::disableSubtitles)) +
            settings.tracks.subtitles.mapIndexed { index, track -> choice("subtitle:$index", track.label, track.selected) { viewModel.selectTrack(track.request) } }
    }
    val note = when {
        pane != SettingsPane.Subtitles -> null
        settings.tracks.subtitles.isEmpty() -> "This video has no subtitles."
        else -> settings.subtitleLoss
    }
    TvPanelList(focus, active, nameOf(pane), entries, note = note)
}

/** What every video starts with. */
@Composable
internal fun PlaybackPanel(viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val defaults by viewModel.playbackDefaults.collectAsStateWithLifecycle()
    val autoPlay by viewModel.autoPlayEnabled.collectAsStateWithLifecycle()
    val entries = PlaybackSetting.entries.map { setting -> PanelEntry(setting.name, setting.label, detail = setting.value(defaults), opens = true) { nav.openPanel(TvPanel.PlaybackChoices(setting)) } } +
        PanelEntry("auto-play", AUTO_PLAY, value = if (autoPlay) "On" else "Off") { viewModel.setAutoPlay(!autoPlay) }
    TvPanelList(focus, active, PLAYBACK, entries, subtitle = PLAYBACK_NOTE)
}

@Composable
internal fun PlaybackChoicesPanel(setting: PlaybackSetting, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val defaults by viewModel.playbackDefaults.collectAsStateWithLifecycle()
    val entries = setting.choices(defaults).map { choice ->
        PanelEntry(choice.label, choice.label, checked = choice.selected) {
            viewModel.setPlaybackDefaults(choice.result)
            nav.popPanel()
        }
    }
    TvPanelList(focus, active, setting.label, entries, subtitle = setting.detail)
}
