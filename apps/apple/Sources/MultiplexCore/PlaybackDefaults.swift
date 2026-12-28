import Foundation

/// A language a viewer can prefer. `codes` are the ways Plex writes it on a stream.
public struct Language: Sendable, Hashable, Identifiable {
    public let label: String
    let codes: Set<String>

    public var id: String { label }

    private init(_ label: String, _ codes: Set<String>) {
        self.label = label
        self.codes = codes
    }

    /// The same list as on Android.
    public static let all = [
        Language("Arabic", ["ar", "ara"]),
        Language("Bengali", ["bn", "ben"]),
        Language("Bulgarian", ["bg", "bul"]),
        Language("Cantonese", ["yue"]),
        Language("Catalan", ["ca", "cat"]),
        Language("Chinese", ["zh", "zho", "chi", "cmn"]),
        Language("Croatian", ["hr", "hrv"]),
        Language("Czech", ["cs", "ces", "cze"]),
        Language("Danish", ["da", "dan"]),
        Language("Dutch", ["nl", "nld", "dut"]),
        Language("English", ["en", "eng"]),
        Language("Estonian", ["et", "est"]),
        Language("Filipino", ["fil", "tl", "tgl"]),
        Language("Finnish", ["fi", "fin"]),
        Language("French", ["fr", "fra", "fre"]),
        Language("German", ["de", "deu", "ger"]),
        Language("Greek", ["el", "ell", "gre"]),
        Language("Hebrew", ["he", "iw", "heb"]),
        Language("Hindi", ["hi", "hin"]),
        Language("Hungarian", ["hu", "hun"]),
        Language("Icelandic", ["is", "isl", "ice"]),
        Language("Indonesian", ["id", "in", "ind"]),
        Language("Italian", ["it", "ita"]),
        Language("Japanese", ["ja", "jpn"]),
        Language("Korean", ["ko", "kor"]),
        Language("Latvian", ["lv", "lav"]),
        Language("Lithuanian", ["lt", "lit"]),
        Language("Malay", ["ms", "msa", "may"]),
        Language("Norwegian", ["no", "nor", "nb", "nob", "nn", "nno"]),
        Language("Persian", ["fa", "fas", "per"]),
        Language("Polish", ["pl", "pol"]),
        Language("Portuguese", ["pt", "por"]),
        Language("Romanian", ["ro", "ron", "rum"]),
        Language("Russian", ["ru", "rus"]),
        Language("Serbian", ["sr", "srp"]),
        Language("Slovak", ["sk", "slk", "slo"]),
        Language("Slovenian", ["sl", "slv"]),
        Language("Spanish", ["es", "spa"]),
        Language("Swedish", ["sv", "swe"]),
        Language("Tamil", ["ta", "tam"]),
        Language("Telugu", ["te", "tel"]),
        Language("Thai", ["th", "tha"]),
        Language("Turkish", ["tr", "tur"]),
        Language("Ukrainian", ["uk", "ukr"]),
        Language("Vietnamese", ["vi", "vie"]),
    ]

    /// `eng`, `en-US` or `en`; `nil` for a language that is not listed.
    public static func of(_ code: String?) -> Language? {
        guard let base = code?.lowercased().split(whereSeparator: { $0 == "-" || $0 == "_" }).first else { return nil }
        return all.first { $0.codes.contains(String(base)) }
    }

    public static func named(_ label: String) -> Language? {
        all.first { $0.label.caseInsensitiveCompare(label) == .orderedSame }
    }

    /// The language of this device.
    public static var device: Language? { of(Locale.preferredLanguages.first) }
}

/// When subtitles show. `plex` leaves it to what the server has marked for the title.
public enum SubtitleMode: String, Sendable, CaseIterable {
    case plex = "Set by Plex"
    case always = "Always"
    case foreignAudio = "With Foreign Audio"
    case never = "Never"
}

/// The audio and subtitle streams of a file; a `nil` subtitle is none.
public struct StreamChoice: Sendable, Equatable {
    public let audioID: Int?
    public let subtitleID: Int?

    public init(audioID: Int?, subtitleID: Int?) {
        self.audioID = audioID
        self.subtitleID = subtitleID
    }

    /// What `item` starts with as Plex has it.
    public init(_ item: MediaItem) {
        self.init(
            audioID: MediaStream.effectiveAudio(in: item.audioStreams)?.id,
            subtitleID: item.subtitleStreams.first(where: \.selected)?.id
        )
    }
}

/// What a video starts with on this device. A `nil` language is Plex's own choice. None of this is
/// sent to Plex as a setting, and what a viewer picks in the player wins for that video.
public struct PlaybackDefaults: Sendable, Equatable {
    public var homeQuality = PlaybackQuality.original
    public var awayQuality = PlaybackQuality.original
    public var audio: Language?
    public var subtitles: Language?
    public var showSubtitles = SubtitleMode.plex

    public init() {}

    public func quality(on server: VerifiedServer) -> PlaybackQuality { server.local ? homeQuality : awayQuality }

    /// Whether any setting could change the tracks Plex has marked.
    public var choosesTracks: Bool { audio != nil || subtitles != nil || showSubtitles != .plex }

    /// The tracks `item` starts with. Where it has none in a preferred language, Plex's choice stays.
    /// Audio is foreign when it is not in the preferred language, or without one in `device`, the
    /// language of the device.
    public func tracks(of item: MediaItem, device: Language?) -> StreamChoice {
        let set = StreamChoice(item)
        let playing = pick(item.audioStreams, in: audio, set: set.audioID) ?? item.audioStreams.first { $0.id == set.audioID }
        let streams = item.subtitleStreams
        let plex = streams.first { $0.id == set.subtitleID }
        let wanted = pick(streams, in: subtitles, set: set.subtitleID)
        let shown: MediaStream? = switch showSubtitles {
        case .plex: plex.map { wanted ?? $0 }
        case .never: nil
        case .always: wanted ?? any(streams, plex: plex, device: device)
        case .foreignAudio:
            if let heard = playing.flatMap(Self.language), let own = audio ?? device, heard != own {
                wanted ?? any(streams, plex: plex, device: device)
            } else {
                // These translate only what is foreign in the film.
                plex.flatMap { $0.forced ? $0 : nil }
            }
        }
        return StreamChoice(audioID: playing?.id, subtitleID: shown?.id)
    }

    private func any(_ streams: [MediaStream], plex: MediaStream?, device: Language?) -> MediaStream? {
        plex ?? pick(streams, in: device, set: nil) ?? streams.first(where: \.isDefault) ?? streams.first { !$0.forced }
    }

    /// The stream in `language`: the one set already if it is one, else a plain one before an SDH,
    /// commentary or forced one.
    private func pick(_ streams: [MediaStream], in language: Language?, set: Int?) -> MediaStream? {
        guard let language else { return nil }
        func rank(_ stream: MediaStream) -> Int {
            if stream.id == set { return 0 }
            let isCommentary = [stream.title, stream.displayTitle, stream.extendedDisplayTitle].contains { $0?.localizedCaseInsensitiveContains("commentary") == true }
            if stream.forced || isCommentary { return 3 }
            return stream.isSDH ? 2 : 1
        }
        let spoken = streams.filter { Self.language($0) == language }
        return spoken.enumerated().min { (rank($0.element), $0.offset) < (rank($1.element), $1.offset) }?.element
    }

    private static func language(_ stream: MediaStream) -> Language? {
        Language.of(stream.languageCode) ?? stream.language.flatMap(Language.named)
    }
}

extension PlaybackDefaults {
    /// What the device keeps, by the setting's name.
    public var saved: [String: String] {
        var saved = ["homeQuality": homeQuality.rawValue, "awayQuality": awayQuality.rawValue, "showSubtitles": showSubtitles.rawValue]
        saved["audio"] = audio?.label
        saved["subtitles"] = subtitles?.label
        return saved
    }

    /// A value that a later version wrote and this one does not know counts as not saved.
    public init(saved: [String: String]) {
        homeQuality = saved["homeQuality"].flatMap(PlaybackQuality.init) ?? .original
        awayQuality = saved["awayQuality"].flatMap(PlaybackQuality.init) ?? .original
        audio = saved["audio"].flatMap(Language.named)
        subtitles = saved["subtitles"].flatMap(Language.named)
        showSubtitles = saved["showSubtitles"].flatMap(SubtitleMode.init) ?? .plex
    }
}

/// The playback settings, in the order and under the names every Multiplex app has them. Auto Play
/// follows them.
public enum PlaybackSetting: String, Sendable, CaseIterable, Identifiable {
    case homeQuality = "Quality at Home"
    case awayQuality = "Quality Away"
    case audioLanguage = "Audio Language"
    case subtitleLanguage = "Subtitle Language"
    case showSubtitles = "Show Subtitles"

    public static let note = "For this device only. What you pick in the player is used for that video instead."
    public static let autoPlayDetail = "Start the next episode by itself"

    public struct Choice: Sendable, Equatable, Identifiable {
        public let label: String
        public let isSelected: Bool
        /// The defaults it leads to.
        public let result: PlaybackDefaults

        public var id: String { label }
    }

    public var id: String { rawValue }

    public var detail: String? {
        switch self {
        case .homeQuality: "On the same network as your server"
        case .awayQuality: "Everywhere else"
        case .audioLanguage, .subtitleLanguage, .showSubtitles: nil
        }
    }

    public func value(in defaults: PlaybackDefaults) -> String {
        choices(from: defaults).first(where: \.isSelected)?.label ?? ""
    }

    public func choices(from defaults: PlaybackDefaults) -> [Choice] {
        switch self {
        case .homeQuality: Self.choices(PlaybackQuality.allCases, \.label, \.homeQuality, defaults)
        case .awayQuality: Self.choices(PlaybackQuality.allCases, \.label, \.awayQuality, defaults)
        case .audioLanguage: Self.choices([nil] + Language.all, Self.label, \.audio, defaults)
        case .subtitleLanguage: Self.choices([nil] + Language.all, Self.label, \.subtitles, defaults)
        case .showSubtitles: Self.choices(SubtitleMode.allCases, \.rawValue, \.showSubtitles, defaults)
        }
    }

    private static func label(_ language: Language?) -> String { language?.label ?? SubtitleMode.plex.rawValue }

    private static func choices<Value: Equatable>(
        _ values: [Value], _ label: (Value) -> String, _ setting: WritableKeyPath<PlaybackDefaults, Value>, _ defaults: PlaybackDefaults
    ) -> [Choice] {
        values.map { value in
            var result = defaults
            result[keyPath: setting] = value
            return Choice(label: label(value), isSelected: value == defaults[keyPath: setting], result: result)
        }
    }
}
