package gg.multiplex.android

import android.content.Context
import gg.multiplex.core.media.MediaKind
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

    private val liveTvKey = "liveTv:${CredentialStore.tokenKey(endpoints)}"

    /** Every server that had Live TV when it was asked last, for the profile that asked. */
    var liveTv: Set<LiveTvServer>
        get() = prefs.getStringSet(liveTvKey, null).orEmpty().map { LiveTvServer(it.substringBefore('/'), it.substringAfter('/')) }.toSet()
        set(value) = prefs.edit().putStringSet(liveTvKey, value.map { "${it.profile}/${it.machineIdentifier}" }.toSet()).apply()

    private val searchesPrefix = "searches:${CredentialStore.tokenKey(endpoints)}:"
    private val _searches = MutableStateFlow(
        prefs.all.mapNotNull { (key, saved) -> (saved as? String)?.takeIf { key.startsWith(searchesPrefix) }?.let { key.removePrefix(searchesPrefix) to it.split('\n') } }.toMap(),
    )

    /** What each profile searched for last, newest first. */
    val searches: StateFlow<Map<String, List<String>>> = _searches.asStateFlow()

    fun setSearches(profile: String, searches: List<String>) {
        prefs.edit().putString(searchesPrefix + profile, searches.joinToString("\n").takeIf { searches.isNotEmpty() }).apply()
        _searches.value = if (searches.isEmpty()) _searches.value - profile else _searches.value + (profile to searches)
    }

    fun forgetSearches() = _searches.value.keys.forEach { setSearches(it, emptyList()) }

    companion object {
        private const val MAX_SEARCHES = 5

        /** [searches] with [words] in front, each of them once. */
        internal fun remembering(words: String, searches: List<String>): List<String> {
            val said = words.trim().replace('\n', ' ')
            return if (said.isEmpty()) searches else (listOf(said) + searches.filterNot { it.equals(said, ignoreCase = true) }).take(MAX_SEARCHES)
        }

        private const val KEY_AUTO_PLAY = "autoPlay"
        private const val KEY_ASKED_FOR_NOTICES = "askedForNotices"
        private const val KEY_HOME_QUALITY = "homeQuality"
        private const val KEY_AWAY_QUALITY = "awayQuality"
        private const val KEY_AUDIO = "audioLanguage"
        private const val KEY_SUBTITLES = "subtitleLanguage"
        private const val KEY_SHOW_SUBTITLES = "showSubtitles"
        private const val KEY_CHOSEN = "chosenTracks"
        private const val MAX_CHOSEN = 500
    }
}

data class LiveTvServer(val profile: String, val machineIdentifier: String) {
    companion object {
        /** [known] once [shelves] are all the servers of [profile]. One that has not answered stays as it was known. */
        fun after(known: Set<LiveTvServer>, profile: String, shelves: List<ServerShelf>): Set<LiveTvServer> {
            val here = shelves.mapNotNull { shelf ->
                val server = LiveTvServer(profile, shelf.id)
                val libraries = (shelf.libraries as? Remote.Loaded)?.value
                server.takeIf { if (libraries == null) server in known else libraries.any { it.kind == MediaKind.LiveTv } }
            }
            return known.filter { it.profile != profile }.toSet() + here
        }
    }
}
