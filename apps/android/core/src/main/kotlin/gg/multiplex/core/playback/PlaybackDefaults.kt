package gg.multiplex.core.playback

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Part
import gg.multiplex.core.media.Stream
import gg.multiplex.core.media.StreamKind
import gg.multiplex.core.media.StreamSelection
import java.util.Locale

/** A language a viewer can prefer. [codes] are the ways Plex writes it on a stream. */
enum class Language(val label: String, vararg codes: String) {
    Arabic("Arabic", "ar", "ara"),
    Bengali("Bengali", "bn", "ben"),
    Bulgarian("Bulgarian", "bg", "bul"),
    Cantonese("Cantonese", "yue"),
    Catalan("Catalan", "ca", "cat"),
    Chinese("Chinese", "zh", "zho", "chi", "cmn"),
    Croatian("Croatian", "hr", "hrv"),
    Czech("Czech", "cs", "ces", "cze"),
    Danish("Danish", "da", "dan"),
    Dutch("Dutch", "nl", "nld", "dut"),
    English("English", "en", "eng"),
    Estonian("Estonian", "et", "est"),
    Filipino("Filipino", "fil", "tl", "tgl"),
    Finnish("Finnish", "fi", "fin"),
    French("French", "fr", "fra", "fre"),
    German("German", "de", "deu", "ger"),
    Greek("Greek", "el", "ell", "gre"),
    Hebrew("Hebrew", "he", "iw", "heb"),
    Hindi("Hindi", "hi", "hin"),
    Hungarian("Hungarian", "hu", "hun"),
    Icelandic("Icelandic", "is", "isl", "ice"),
    Indonesian("Indonesian", "id", "in", "ind"),
    Italian("Italian", "it", "ita"),
    Japanese("Japanese", "ja", "jpn"),
    Korean("Korean", "ko", "kor"),
    Latvian("Latvian", "lv", "lav"),
    Lithuanian("Lithuanian", "lt", "lit"),
    Malay("Malay", "ms", "msa", "may"),
    Norwegian("Norwegian", "no", "nor", "nb", "nob", "nn", "nno"),
    Persian("Persian", "fa", "fas", "per"),
    Polish("Polish", "pl", "pol"),
    Portuguese("Portuguese", "pt", "por"),
    Romanian("Romanian", "ro", "ron", "rum"),
    Russian("Russian", "ru", "rus"),
    Serbian("Serbian", "sr", "srp"),
    Slovak("Slovak", "sk", "slk", "slo"),
    Slovenian("Slovenian", "sl", "slv"),
    Spanish("Spanish", "es", "spa"),
    Swedish("Swedish", "sv", "swe"),
    Tamil("Tamil", "ta", "tam"),
    Telugu("Telugu", "te", "tel"),
    Thai("Thai", "th", "tha"),
    Turkish("Turkish", "tr", "tur"),
    Ukrainian("Ukrainian", "uk", "ukr"),
    Vietnamese("Vietnamese", "vi", "vie"),
    ;

    private val codes = codes.toSet()

    companion object {
        /** `eng`, `en-US` or `en`; null for a language that is not listed. */
        fun of(code: String?): Language? {
            val base = code?.lowercase(Locale.ROOT)?.substringBefore('-')?.substringBefore('_') ?: return null
            return entries.firstOrNull { base in it.codes }
        }
    }
}

/** When subtitles show. [Plex] leaves it to what the server has marked for the title. */
enum class SubtitleMode(val label: String) {
    Plex(SET_BY_PLEX),
    Always("Always"),
    ForeignAudio("With Foreign Audio"),
    Never("Never"),
}

const val SET_BY_PLEX = "Set by Plex"

/**
 * What a video starts with on this device. A null language is Plex's own choice. None of this is
 * sent to Plex as a setting, and what a viewer picks in the player wins for that video.
 */
data class PlaybackDefaults(
    val homeQuality: PlaybackQuality = PlaybackQuality.Original,
    val awayQuality: PlaybackQuality = PlaybackQuality.Original,
    val audio: Language? = null,
    val subtitles: Language? = null,
    val showSubtitles: SubtitleMode = SubtitleMode.Plex,
) {
    fun quality(server: VerifiedServer): PlaybackQuality = if (server.local) homeQuality else awayQuality

    /**
     * The tracks [part] starts with. Where it has none in a preferred language, Plex's choice
     * stays. Audio is foreign when it is not in the preferred language, or without one in [device],
     * the language of the device.
     */
    fun tracks(part: Part, device: Language?): StreamSelection {
        val set = StreamSelection.of(part)
        val audioStreams = part.streams(StreamKind.Audio)
        val playing = pick(audioStreams, audio, set.audioStreamId) ?: audioStreams.firstOrNull { it.id == set.audioStreamId }
        val subtitleStreams = part.streams(StreamKind.Subtitle)
        val plexSubtitle = subtitleStreams.firstOrNull { it.id == set.subtitleStreamId }
        val wanted = pick(subtitleStreams, subtitles, set.subtitleStreamId)
        val shown = when (showSubtitles) {
            SubtitleMode.Plex -> plexSubtitle?.let { wanted ?: it }
            SubtitleMode.Never -> null
            SubtitleMode.Always -> wanted ?: anySubtitle(subtitleStreams, plexSubtitle, device)
            SubtitleMode.ForeignAudio -> {
                val heard = playing?.let(::languageOf)
                val own = audio ?: device
                when {
                    heard != null && own != null && heard != own -> wanted ?: anySubtitle(subtitleStreams, plexSubtitle, device)
                    // These translate only what is foreign in the film.
                    else -> plexSubtitle?.takeIf { it.forced }
                }
            }
        }
        return StreamSelection(playing?.id, shown?.id)
    }

    private fun anySubtitle(streams: List<Stream>, plex: Stream?, device: Language?): Stream? =
        plex ?: pick(streams, device, null) ?: streams.firstOrNull { it.default } ?: streams.firstOrNull { !it.forced }

    /** The stream in [language]: the one set already if it is one, else a plain one before a commentary, forced or SDH one. */
    private fun pick(streams: List<Stream>, language: Language?, set: Long?): Stream? {
        if (language == null) return null
        return streams.filter { languageOf(it) == language }.minByOrNull { stream ->
            when {
                stream.id == set -> 0
                stream.forced || COMMENTARY.containsMatchIn(stream.label + stream.title.orEmpty()) -> 3
                stream.hearingImpaired -> 2
                else -> 1
            }
        }
    }

    private fun languageOf(stream: Stream): Language? = Language.of(stream.languageCode) ?: Language.entries.firstOrNull { it.label.equals(stream.language, ignoreCase = true) }

    private companion object {
        val COMMENTARY = Regex("commentary", RegexOption.IGNORE_CASE)
    }
}

/** One choice of a [PlaybackSetting], and the defaults it leads to. */
data class SettingChoice(val label: String, val selected: Boolean, val result: PlaybackDefaults)

/** The playback settings, in the order and under the names every Multiplex app has them. Auto Play follows them. */
enum class PlaybackSetting(val label: String, val detail: String? = null) {
    HomeQuality("Quality at Home", "On the same network as your server"),
    AwayQuality("Quality Away", "Everywhere else"),
    AudioLanguage("Audio Language"),
    SubtitleLanguage("Subtitle Language"),
    ShowSubtitles("Show Subtitles"),
    ;

    fun value(defaults: PlaybackDefaults): String = choices(defaults).first { it.selected }.label

    fun choices(defaults: PlaybackDefaults): List<SettingChoice> = when (this) {
        HomeQuality -> PlaybackQuality.entries.map { SettingChoice(it.label, it == defaults.homeQuality, defaults.copy(homeQuality = it)) }
        AwayQuality -> PlaybackQuality.entries.map { SettingChoice(it.label, it == defaults.awayQuality, defaults.copy(awayQuality = it)) }
        AudioLanguage -> languages(defaults.audio) { defaults.copy(audio = it) }
        SubtitleLanguage -> languages(defaults.subtitles) { defaults.copy(subtitles = it) }
        ShowSubtitles -> SubtitleMode.entries.map { SettingChoice(it.label, it == defaults.showSubtitles, defaults.copy(showSubtitles = it)) }
    }

    private fun languages(set: Language?, change: (Language?) -> PlaybackDefaults): List<SettingChoice> =
        (listOf(null) + Language.entries).map { SettingChoice(it?.label ?: SET_BY_PLEX, it == set, change(it)) }
}
