package gg.multiplex.android

import android.content.Context
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.playback.Language
import gg.multiplex.core.playback.PlaybackDefaults
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.SubtitleMode
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

/** Choices this device remembers. None of them are secrets, and none are sent to Plex. */
class AppPreferences(context: Context, endpoints: Endpoints) {
    private val prefs = context.getSharedPreferences("preferences", Context.MODE_PRIVATE)
    private val libraryKey = "lastLibrary:${CredentialStore.tokenKey(endpoints)}"

    /** Whether the viewer was asked once if notices may be shown. */
    var hasAskedForNotices: Boolean
        get() = prefs.getBoolean(KEY_ASKED_FOR_NOTICES, false)
        set(value) = prefs.edit().putBoolean(KEY_ASKED_FOR_NOTICES, value).apply()

    private val _autoPlay = MutableStateFlow(prefs.getBoolean(KEY_AUTO_PLAY, true))

    /** Whether the next episode starts by itself. On until turned off. */
    val autoPlay: StateFlow<Boolean> = _autoPlay.asStateFlow()

    fun setAutoPlay(enabled: Boolean) {
        prefs.edit().putBoolean(KEY_AUTO_PLAY, enabled).apply()
        _autoPlay.value = enabled
    }

    private val _playback = MutableStateFlow(
        PlaybackDefaults(
            homeQuality = saved(KEY_HOME_QUALITY, PlaybackQuality.Original),
            awayQuality = saved(KEY_AWAY_QUALITY, PlaybackQuality.Original),
            audio = saved<Language>(KEY_AUDIO),
            subtitles = saved<Language>(KEY_SUBTITLES),
            showSubtitles = saved(KEY_SHOW_SUBTITLES, SubtitleMode.Plex),
        ),
    )

    /** What a video starts with. */
    val playback: StateFlow<PlaybackDefaults> = _playback.asStateFlow()

    fun setPlayback(defaults: PlaybackDefaults) {
        prefs.edit()
            .putString(KEY_HOME_QUALITY, defaults.homeQuality.name)
            .putString(KEY_AWAY_QUALITY, defaults.awayQuality.name)
            .putString(KEY_AUDIO, defaults.audio?.name)
            .putString(KEY_SUBTITLES, defaults.subtitles?.name)
            .putString(KEY_SHOW_SUBTITLES, defaults.showSubtitles.name)
            .apply()
        _playback.value = defaults
    }

    /** A name that a later version wrote and this one does not know counts as not saved. */
    private inline fun <reified T : Enum<T>> saved(key: String): T? = prefs.getString(key, null)?.let { name -> enumValues<T>().firstOrNull { it.name == name } }
    private inline fun <reified T : Enum<T>> saved(key: String, default: T): T = saved<T>(key) ?: default

    /** Videos whose tracks the viewer chose in the player, newest last, so the defaults leave them alone. */
    private var chosen: List<String> = prefs.getString(KEY_CHOSEN, null)?.split('\n').orEmpty()

    fun hasChosenTracks(machineIdentifier: String, part: Long): Boolean = "$machineIdentifier/$part" in chosen

    fun rememberChosenTracks(machineIdentifier: String, part: Long) {
        val video = "$machineIdentifier/$part"
        chosen = (chosen - video + video).takeLast(MAX_CHOSEN)
        prefs.edit().putString(KEY_CHOSEN, chosen.joinToString("\n")).apply()
    }

    /** The library open last, as [LibraryRef.saved]. */
    var lastLibrary: LibraryRef?
        get() = prefs.getString(libraryKey, null)?.let(LibraryRef::parse)
        set(value) {
            prefs.edit().putString(libraryKey, value?.saved).apply()
        }

    private companion object {
        const val KEY_AUTO_PLAY = "autoPlay"
        const val KEY_ASKED_FOR_NOTICES = "askedForNotices"
        const val KEY_HOME_QUALITY = "homeQuality"
        const val KEY_AWAY_QUALITY = "awayQuality"
        const val KEY_AUDIO = "audioLanguage"
        const val KEY_SUBTITLES = "subtitleLanguage"
        const val KEY_SHOW_SUBTITLES = "showSubtitles"
        const val KEY_CHOSEN = "chosenTracks"
        const val MAX_CHOSEN = 500
    }
}
