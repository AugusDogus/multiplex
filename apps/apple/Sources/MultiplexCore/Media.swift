import Foundation

/// The five first-class Multiplex media kinds.
public enum MediaKind: String, Sendable, Hashable, CaseIterable, Codable {
    case movies
    case tv
    case liveTV
    case music
    case photos

    /// Plex section `type` to the kind it is presented as. Live TV comes from DVRs, not sections.
    public init?(sectionType: String) {
        switch sectionType {
        case "movie": self = .movies
        case "show": self = .tv
        case "artist": self = .music
        case "photo": self = .photos
        default: return nil
        }
    }

    public var label: String {
        switch self {
        case .movies: "Movies"
        case .tv: "TV Shows"
        case .liveTV: "Live TV"
        case .music: "Music"
        case .photos: "Photos"
        }
    }
}

public struct LibrarySection: Codable, Sendable, Hashable, Identifiable {
    public let key: String
    public let type: String
    public let title: String
    private let art: String?
    /// Plex's mosaic of what is in it. A listing does not always name it.
    private let composite: String?
    private let updatedAt: LenientNumber?
    public var id: String { key }

    public init(key: String, type: String, title: String, art: String? = nil, composite: String? = nil, updatedAt: Int? = nil) {
        self.key = key
        self.type = type
        self.title = title
        self.art = art
        self.composite = composite
        self.updatedAt = updatedAt.map { LenientNumber(Double($0)) }
    }

    /// What stands for this library alone: Plex gives those without art of their own a stock picture of their type.
    public var picturePath: String? {
        if let art, !art.hasPrefix("/:/resources/") { return art }
        let mosaic = updatedAt?.value.map { "/library/sections/\(PlexURL.encodePathSegment(key))/composite/\($0.whole)" }
        return composite ?? mosaic ?? art
    }
}

/// One audio, video or subtitle stream on a `MediaPart`.
public struct MediaStream: Codable, Sendable, Hashable, Identifiable {
    public enum Kind: Sendable, Hashable {
        case video
        case audio
        case subtitle
        case other(Int)
    }

    public let id: Int
    public let streamType: Int
    public let index: Int?
    public let key: String?
    public let codec: String?
    public let language: String?
    public let languageCode: String?
    public let displayTitle: String?
    public let extendedDisplayTitle: String?
    public let title: String?
    public let channels: Int?
    public let width: Int?
    public let height: Int?
    public let bitDepth: Int?
    /// Transfer curve: `smpte2084` (HDR10, Dolby Vision) or `arib-std-b67` (HLG) for HDR.
    public let colorTrc: String?
    /// Dolby Vision profile; nil when the video is not Dolby Vision.
    public let dolbyVisionProfile: Int?
    /// Frames per second, as Plex sends it (`23.976`).
    public let frameRate: Double?
    public let profile: String?
    /// Kilobits per second.
    public let bitrate: Double?
    public let audioChannelLayout: String?
    public fileprivate(set) var selected: Bool
    public let forced: Bool
    public let hearingImpaired: Bool
    public let isDefault: Bool

    public var isHDR: Bool { colorTrc == "smpte2084" || colorTrc == "arib-std-b67" }

    public var kind: Kind {
        switch streamType {
        case 1: .video
        case 2: .audio
        case 3: .subtitle
        default: .other(streamType)
        }
    }

    /// True when this subtitle stream is bitmap-based (PGS, VobSub, DVB) and needs burn-in on AVPlayer.
    public var isImageSubtitle: Bool {
        guard kind == .subtitle, let normalized = codec?.lowercased() else { return false }
        let bitmapCodecs: Set<String> = [
            "pgs", "hdmv_pgs_subtitle", "vobsub", "dvd_subtitle", "dvb_subtitle", "dvbsub", "xsub", "bitmap",
        ]
        return bitmapCodecs.contains(normalized)
    }

    /// True when this subtitle stream has an external Plex `key` and can be rendered client-side.
    public var isSidecarTextSubtitle: Bool {
        guard kind == .subtitle, let key, !key.isEmpty, !isImageSubtitle else { return false }
        return true
    }

    /// True when this stream is marked for deaf/hard-of-hearing (SDH / closed captions).
    public var isSDH: Bool {
        if hearingImpaired { return true }
        let fields = [title, displayTitle, extendedDisplayTitle].compactMap { $0 }
        return fields.contains { Self.mentionsSDH($0) }
    }

    public var label: String {
        if kind == .subtitle {
            return subtitleBaseLabel
        }
        if let extendedDisplayTitle, !extendedDisplayTitle.isEmpty { return extendedDisplayTitle }
        if let displayTitle, !displayTitle.isEmpty { return displayTitle }
        var parts: [String] = []
        let language = if let language, !language.isEmpty { language } else { languageCode.flatMap(Self.languageName) }
        if let language { parts.append(language) }
        if let title, !title.isEmpty, title != language { parts.append(title) }
        if let codec, !codec.isEmpty { parts.append(codec.uppercased()) }
        if forced { parts.append("Forced") }
        return parts.isEmpty ? "Track \(id)" : parts.joined(separator: " · ")
    }

    /// `English` for `eng`; nothing for `und`, which says nobody knows.
    private static func languageName(_ code: String) -> String? {
        guard !code.isEmpty, code != "und" else { return nil }
        return Locale.current.localizedString(forLanguageCode: code)
    }

    private var subtitleBaseLabel: String {
        let rawBase: String
        if let extended = extendedDisplayTitle.map(Self.stripRawSubtitleCodecTags), !extended.isEmpty {
            rawBase = extended
        } else if let display = displayTitle.map(Self.stripRawSubtitleCodecTags), !display.isEmpty {
            rawBase = display
        } else if let language, !language.isEmpty {
            rawBase = language
        } else if let title = title.map(Self.stripRawSubtitleCodecTags), !title.isEmpty {
            rawBase = title
        } else {
            rawBase = "Track \(id)"
        }

        var label = rawBase
        if isSDH, !Self.mentionsSDH(label) {
            label = "\(label) SDH"
        }
        return label
    }

    /// Resolves the effective audio stream using Plex's precedence:
    /// explicit `selected`, then explicit `isDefault`, then the first audio stream.
    public static func effectiveAudio(in streams: [MediaStream]) -> MediaStream? {
        let audio = streams.filter { $0.kind == .audio }
        return audio.first(where: \.selected)
            ?? audio.first(where: \.isDefault)
            ?? audio.first
    }

    /// Structured display model for track pickers: a crisp primary title plus an optional
    /// secondary metadata line (codec, channels, title, region/script, SDH/Forced, format).
    public struct TrackPresentation: Sendable, Equatable {
        public let title: String
        public let detail: String?

        public init(title: String, detail: String? = nil) {
            self.title = title
            self.detail = detail
        }
    }

    /// Builds structured `(title, detail)` rows for track picker sheets so codec, channel layout,
    /// track title, region/script, SDH/Forced, and subtitle format disambiguate cleanly without
    /// noisy `#1`/`#2` labels whenever real metadata differentiates tracks.
    public static func trackPresentations(for streams: [MediaStream]) -> [Int: TrackPresentation] {
        var baseGroups: [String: [MediaStream]] = [:]
        for stream in streams {
            baseGroups[stream.label, default: []].append(stream)
        }

        var draft: [Int: TrackPresentation] = [:]
        for stream in streams {
            let base = stream.label
            let peers = baseGroups[base] ?? [stream]
            if stream.kind == .subtitle {
                draft[stream.id] = subtitlePresentation(for: stream, base: base, peers: peers)
            } else {
                draft[stream.id] = nonSubtitlePresentation(for: stream, base: base, peers: peers)
            }
        }

        // If two tracks still have identical (title, detail), apply default marker when distinguishing,
        // and only append an ordinal fallback if every metadata field is genuinely identical.
        var pairCounts: [String: Int] = [:]
        func key(for p: TrackPresentation) -> String { "\(p.title)\u{1F}\(p.detail ?? "")" }
        for stream in streams {
            if let p = draft[stream.id] {
                pairCounts[key(for: p), default: 0] += 1
            }
        }

        var refined: [Int: TrackPresentation] = [:]
        for stream in streams {
            guard var p = draft[stream.id] else { continue }
            let pairKey = key(for: p)
            if (pairCounts[pairKey] ?? 0) > 1 {
                let colliding = streams.filter { draft[$0.id].map(key) == pairKey }
                let hasDefault = colliding.contains(where: \.isDefault)
                let hasNonDefault = colliding.contains { !$0.isDefault }
                if hasDefault && hasNonDefault && stream.isDefault {
                    let nextDetail = [p.detail, "Default"].compactMap { $0 }.filter { !$0.isEmpty }.joined(separator: " · ")
                    p = TrackPresentation(title: p.title, detail: nextDetail)
                }
            }
            refined[stream.id] = p
        }

        var seen: [String: Int] = [:]
        var result: [Int: TrackPresentation] = [:]
        for stream in streams {
            guard let p = refined[stream.id] else { continue }
            let pairKey = key(for: p)
            let occurrence = (seen[pairKey] ?? 0) + 1
            seen[pairKey] = occurrence
            if occurrence > 1 {
                result[stream.id] = TrackPresentation(title: "\(p.title) #\(occurrence)", detail: p.detail)
            } else {
                result[stream.id] = p
            }
        }
        return result
    }

    private static func subtitlePresentation(
        for stream: MediaStream,
        base: String,
        peers: [MediaStream]
    ) -> TrackPresentation {
        var workingTitle = base
        var metadata: [String] = []

        if let rawTitle = stream.title {
            let cleanTitle = stripRawSubtitleCodecTags(rawTitle)
            if !cleanTitle.isEmpty,
               cleanTitle.localizedCaseInsensitiveCompare(workingTitle) != .orderedSame,
               !workingTitle.localizedCaseInsensitiveContains(cleanTitle) {
                if cleanTitle.lowercased().hasPrefix(workingTitle.lowercased()) {
                    workingTitle = cleanTitle
                } else {
                    metadata.append(cleanTitle)
                }
            }
        }

        let peerQualifiers = Set(peers.compactMap { friendlyLanguageQualifier(for: $0.languageCode) })
        if peerQualifiers.count > 1,
           let qualifier = friendlyLanguageQualifier(for: stream.languageCode),
           !workingTitle.localizedCaseInsensitiveContains(qualifier),
           !metadata.contains(where: { $0.localizedCaseInsensitiveContains(qualifier) }) {
            metadata.append(qualifier)
        }

        if stream.isSDH, !mentionsSDH(workingTitle), !metadata.contains(where: { mentionsSDH($0) }) {
            metadata.append("SDH")
        }

        if stream.forced,
           !workingTitle.localizedCaseInsensitiveContains("forced"),
           !metadata.contains(where: { $0.localizedCaseInsensitiveContains("forced") }) {
            metadata.append("Forced")
        }

        if let codecName = friendlySubtitleCodec(stream.codec),
           !workingTitle.localizedCaseInsensitiveContains(codecName),
           !metadata.contains(where: { $0.localizedCaseInsensitiveContains(codecName) }) {
            metadata.append(codecName)
        }

        if stream.key != nil,
           !workingTitle.localizedCaseInsensitiveContains("external"),
           !metadata.contains(where: { $0.localizedCaseInsensitiveContains("external") }) {
            metadata.append("External")
        }

        return TrackPresentation(
            title: workingTitle,
            detail: metadata.isEmpty ? nil : metadata.joined(separator: " · ")
        )
    }

    private static func nonSubtitlePresentation(
        for stream: MediaStream,
        base: String,
        peers: [MediaStream]
    ) -> TrackPresentation {
        var metadata: [String] = []

        if let title = stream.title?.trimmingCharacters(in: .whitespacesAndNewlines),
           !title.isEmpty,
           !base.localizedCaseInsensitiveContains(title) {
            metadata.append(title)
        }

        let peerQualifiers = Set(peers.compactMap { friendlyLanguageQualifier(for: $0.languageCode) })
        if peerQualifiers.count > 1,
           let qualifier = friendlyLanguageQualifier(for: stream.languageCode),
           !base.localizedCaseInsensitiveContains(qualifier),
           !metadata.contains(where: { $0.localizedCaseInsensitiveContains(qualifier) }) {
            metadata.append(qualifier)
        }

        if let codecName = friendlyAudioCodec(stream.codec),
           !containsAudioCodec(base, codec: stream.codec, friendly: codecName),
           !metadata.contains(where: { containsAudioCodec($0, codec: stream.codec, friendly: codecName) }) {
            metadata.append(codecName)
        }

        if let channels = stream.channels, stream.kind == .audio,
           let channelText = friendlyChannelLayout(channels),
           !containsChannelLayout(base, channels: channels, friendly: channelText),
           !metadata.contains(where: { containsChannelLayout($0, channels: channels, friendly: channelText) }) {
            metadata.append(channelText)
        }

        if stream.forced, !base.localizedCaseInsensitiveContains("forced") {
            metadata.append("Forced")
        }

        return TrackPresentation(
            title: base,
            detail: metadata.isEmpty ? nil : metadata.joined(separator: " · ")
        )
    }

    /// Clean human-readable audio codec label (e.g. `dca` -> `DTS`, `eac3` -> `EAC3`, `truehd` -> `TrueHD`).
    public static func friendlyAudioCodec(_ codec: String?) -> String? {
        guard let normalized = codec?.trimmingCharacters(in: .whitespacesAndNewlines).lowercased(),
              !normalized.isEmpty
        else { return nil }
        if normalized.hasPrefix("pcm") { return "PCM" }
        switch normalized {
        case "dca", "dts": return "DTS"
        case "truehd": return "TrueHD"
        case "eac3", "ec-3", "ec3": return "EAC3"
        case "ac3", "ac-3": return "AC3"
        case "aac": return "AAC"
        case "flac": return "FLAC"
        case "alac": return "ALAC"
        case "opus": return "Opus"
        case "vorbis": return "Vorbis"
        case "mp3": return "MP3"
        default: return normalized.uppercased()
        }
    }

    /// Clean human-readable audio channel layout label (`1` -> `Mono`, `2` -> `Stereo`, `6` -> `5.1`, `8` -> `7.1`).
    public static func friendlyChannelLayout(_ channels: Int) -> String? {
        guard channels > 0 else { return nil }
        switch channels {
        case 1: return "Mono"
        case 2: return "Stereo"
        case 6: return "5.1"
        case 8: return "7.1"
        default: return "\(channels)ch"
        }
    }

    /// Converts a BCP-47 script or region subtag (e.g. `zh-Hans`, `pt-BR`, `es-419`) into a
    /// concise human-readable qualifier (`Simplified`, `Brazil`, `Latin America`).
    public static func friendlyLanguageQualifier(for tag: String?) -> String? {
        guard let raw = tag?.trimmingCharacters(in: .whitespacesAndNewlines), !raw.isEmpty else { return nil }
        let parts = raw.replacingOccurrences(of: "_", with: "-").split(separator: "-").map(String.init)
        guard parts.count >= 2 else { return nil }

        for subtag in parts.dropFirst() {
            let lower = subtag.lowercased()
            switch lower {
            case "hans": return "Simplified"
            case "hant": return "Traditional"
            case "latn": return "Latin"
            case "cyrl": return "Cyrillic"
            case "419": return "Latin America"
            case "us": return "US"
            case "gb", "uk": return "UK"
            case "br": return "Brazil"
            case "pt": return "Portugal"
            case "es": return "Spain"
            case "mx": return "Mexico"
            case "ca": return "Canada"
            case "fr": return "France"
            case "tw": return "Taiwan"
            case "hk": return "Hong Kong"
            case "cn": return "China"
            default:
                if subtag.count == 2 || (subtag.count == 3 && subtag.allSatisfy(\.isNumber)) {
                    if let localized = Locale(identifier: "en").localizedString(forRegionCode: subtag), !localized.isEmpty {
                        return localized
                    }
                    return subtag.uppercased()
                }
            }
        }
        return nil
    }

    private static func containsAudioCodec(_ text: String, codec: String?, friendly: String) -> Bool {
        if text.localizedCaseInsensitiveContains(friendly) { return true }
        if let codec, !codec.isEmpty, text.localizedCaseInsensitiveContains(codec) { return true }
        let lower = codec?.lowercased() ?? ""
        if lower == "eac3" || lower == "ec-3" || lower == "ec3" {
            return text.localizedCaseInsensitiveContains("dd+") || text.localizedCaseInsensitiveContains("dolby digital plus")
        }
        if lower == "ac3" || lower == "ac-3" {
            return text.localizedCaseInsensitiveContains("dolby digital")
        }
        return false
    }

    private static func containsChannelLayout(_ text: String, channels: Int, friendly: String) -> Bool {
        if text.localizedCaseInsensitiveContains(friendly) { return true }
        switch channels {
        case 1:
            return text.localizedCaseInsensitiveContains("1.0") || text.localizedCaseInsensitiveContains("1ch")
        case 2:
            return text.localizedCaseInsensitiveContains("2.0") || text.localizedCaseInsensitiveContains("2ch")
        case 6:
            return text.localizedCaseInsensitiveContains("6ch")
        case 8:
            return text.localizedCaseInsensitiveContains("8ch")
        default:
            return false
        }
    }

    private static let suppressedSubtitleCodecs: Set<String> = [
        "mov_text", "tx3g", "text", "utf8", "cea_608", "eia_608", "cea_708", "eia_708",
    ]

    private static func friendlySubtitleCodec(_ codec: String?) -> String? {
        guard let normalized = codec?.trimmingCharacters(in: .whitespacesAndNewlines).lowercased(),
              !normalized.isEmpty,
              !suppressedSubtitleCodecs.contains(normalized)
        else { return nil }
        switch normalized {
        case "pgs", "hdmv_pgs_subtitle": return "PGS"
        case "vobsub", "dvd_subtitle": return "VobSub"
        case "dvb_subtitle", "dvbsub": return "DVB"
        case "srt", "subrip": return "SRT"
        case "webvtt", "vtt": return "VTT"
        case "ass", "ssa": return "ASS"
        default: return normalized.uppercased()
        }
    }

    private static func stripRawSubtitleCodecTags(_ raw: String) -> String {
        var result = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        let noisyTokens = ["MOV_TEXT", "TX3G", "CEA_608", "CEA_708", "EIA_608", "EIA_708"]
        for token in noisyTokens {
            result = result.replacingOccurrences(of: "(\(token))", with: "", options: .caseInsensitive)
            result = result.replacingOccurrences(of: " \(token)", with: "", options: .caseInsensitive)
            result = result.replacingOccurrences(of: "\(token) ", with: "", options: .caseInsensitive)
            result = result.replacingOccurrences(of: "(\(token), ", with: "(", options: .caseInsensitive)
            result = result.replacingOccurrences(of: ", \(token))", with: ")", options: .caseInsensitive)
            result = result.replacingOccurrences(of: "· \(token)", with: "", options: .caseInsensitive)
            if result.caseInsensitiveCompare(token) == .orderedSame {
                result = ""
            }
        }
        result = result.replacingOccurrences(of: "()", with: "")
        while result.contains("  ") {
            result = result.replacingOccurrences(of: "  ", with: " ")
        }
        return result.trimmingCharacters(in: .whitespacesAndNewlines.union(CharacterSet(charactersIn: "·-")))
    }

    private static func mentionsSDH(_ text: String) -> Bool {
        let lower = text.lowercased()
        if lower.contains("hearing impaired") || lower.contains("closed caption") {
            return true
        }
        let tokens = lower.split { !$0.isLetter && !$0.isNumber }
        return tokens.contains("sdh") || tokens.contains("cc")
    }

    enum CodingKeys: String, CodingKey {
        case id, streamType, index, key, codec, language, languageCode, displayTitle, extendedDisplayTitle
        case title, channels, width, height, bitDepth, colorTrc, frameRate, profile, bitrate, audioChannelLayout
        case selected, forced, hearingImpaired
        case isDefault = "default"
        case dolbyVisionProfile = "DOVIProfile"
    }

    public init(
        id: Int,
        streamType: Int,
        index: Int? = nil,
        key: String? = nil,
        codec: String? = nil,
        language: String? = nil,
        languageCode: String? = nil,
        displayTitle: String? = nil,
        extendedDisplayTitle: String? = nil,
        title: String? = nil,
        channels: Int? = nil,
        width: Int? = nil,
        height: Int? = nil,
        bitDepth: Int? = nil,
        colorTrc: String? = nil,
        dolbyVisionProfile: Int? = nil,
        frameRate: Double? = nil,
        profile: String? = nil,
        bitrate: Double? = nil,
        audioChannelLayout: String? = nil,
        selected: Bool = false,
        forced: Bool = false,
        hearingImpaired: Bool = false,
        isDefault: Bool = false
    ) {
        self.id = id
        self.streamType = streamType
        self.index = index
        self.key = key
        self.codec = codec
        self.language = language
        self.languageCode = languageCode
        self.displayTitle = displayTitle
        self.extendedDisplayTitle = extendedDisplayTitle
        self.title = title
        self.channels = channels
        self.width = width
        self.height = height
        self.bitDepth = bitDepth
        self.colorTrc = colorTrc
        self.dolbyVisionProfile = dolbyVisionProfile
        self.frameRate = frameRate
        self.profile = profile
        self.bitrate = bitrate
        self.audioChannelLayout = audioChannelLayout
        self.selected = selected
        self.forced = forced
        self.hearingImpaired = hearingImpaired
        self.isDefault = isDefault
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        id = try c.decodeFlexibleInt(forKey: .id)
        streamType = try c.decodeFlexibleInt(forKey: .streamType)
        index = c.decodeOptionalFlexibleInt(forKey: .index)
        key = try c.decodeIfPresent(String.self, forKey: .key)
        codec = try c.decodeIfPresent(String.self, forKey: .codec)
        language = try c.decodeIfPresent(String.self, forKey: .language)
        languageCode = try c.decodeIfPresent(String.self, forKey: .languageCode)
        displayTitle = try c.decodeIfPresent(String.self, forKey: .displayTitle)
        extendedDisplayTitle = try c.decodeIfPresent(String.self, forKey: .extendedDisplayTitle)
        title = try c.decodeIfPresent(String.self, forKey: .title)
        channels = try c.decodeIfPresent(Int.self, forKey: .channels)
        width = try c.decodeIfPresent(Int.self, forKey: .width)
        height = try c.decodeIfPresent(Int.self, forKey: .height)
        bitDepth = c.decodeOptionalFlexibleInt(forKey: .bitDepth)
        colorTrc = try? c.decodeIfPresent(String.self, forKey: .colorTrc)
        dolbyVisionProfile = c.decodeOptionalFlexibleInt(forKey: .dolbyVisionProfile)
        frameRate = c.decodeOptionalFlexibleDouble(forKey: .frameRate)
        profile = try? c.decodeIfPresent(String.self, forKey: .profile)
        bitrate = c.decodeOptionalFlexibleDouble(forKey: .bitrate)
        audioChannelLayout = try? c.decodeIfPresent(String.self, forKey: .audioChannelLayout)
        selected = try c.decodeFlexibleBool(forKey: .selected)
        forced = try c.decodeFlexibleBool(forKey: .forced)
        hearingImpaired = try c.decodeFlexibleBool(forKey: .hearingImpaired)
        isDefault = try c.decodeFlexibleBool(forKey: .isDefault)
    }
}

/// Intro or credits time window returned when `?includeMarkers=1` is requested.
public struct MediaMarker: Codable, Sendable, Hashable, Identifiable {
    public enum Kind: Sendable, Hashable {
        case intro
        case credits
        case other(String)
    }

    public let type: String
    public let startTimeOffset: UInt64
    public let endTimeOffset: UInt64
    public let isFinal: Bool

    public var id: String { "\(type)-\(startTimeOffset)-\(endTimeOffset)" }

    public var kind: Kind {
        switch type.lowercased() {
        case "intro": .intro
        case "credits": .credits
        default: .other(type)
        }
    }

    public func contains(positionMs: UInt64) -> Bool {
        positionMs >= startTimeOffset && positionMs < endTimeOffset
    }

    enum CodingKeys: String, CodingKey {
        case type, startTimeOffset, endTimeOffset
        case isFinal = "final"
    }

    public init(type: String, startTimeOffset: UInt64, endTimeOffset: UInt64, isFinal: Bool = false) {
        self.type = type
        self.startTimeOffset = startTimeOffset
        self.endTimeOffset = endTimeOffset
        self.isFinal = isFinal
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        type = try c.decode(String.self, forKey: .type)
        startTimeOffset = UInt64(max(0, try c.decode(Int64.self, forKey: .startTimeOffset)))
        endTimeOffset = UInt64(max(0, try c.decode(Int64.self, forKey: .endTimeOffset)))
        isFinal = try c.decodeFlexibleBool(forKey: .isFinal)
    }
}

extension KeyedDecodingContainer {
    func decodeFlexibleBool(forKey key: Key) throws -> Bool {
        if let value = try? decodeIfPresent(Bool.self, forKey: key) { return value }
        if let value = try? decodeIfPresent(Int.self, forKey: key) { return value != 0 }
        if let value = try? decodeIfPresent(String.self, forKey: key) { return value == "1" || value.lowercased() == "true" }
        return false
    }

    func decodeFlexibleInt(forKey key: Key) throws -> Int {
        if let value = try? decode(Int.self, forKey: key) { return value }
        let raw = try decode(String.self, forKey: key)
        if let parsed = Int(raw) { return parsed }
        throw DecodingError.dataCorruptedError(forKey: key, in: self, debugDescription: "Expected integer for \(key.stringValue), got '\(raw)'")
    }

    func decodeOptionalFlexibleInt(forKey key: Key) -> Int? {
        if let value = try? decodeIfPresent(Int.self, forKey: key) { return value }
        if let raw = try? decodeIfPresent(String.self, forKey: key) { return Int(raw) }
        return nil
    }

    func decodeOptionalFlexibleDouble(forKey key: Key) -> Double? {
        if let value = try? decodeIfPresent(Double.self, forKey: key) { return value }
        if let raw = try? decodeIfPresent(String.self, forKey: key) { return Double(raw) }
        return nil
    }
}

/// Snapshot of a raw container audio track (e.g. `AVAssetTrack` when `AVMediaSelectionGroup`
/// `.audible` is absent or empty).
public struct RawAudioTrackSnapshot: Sendable, Hashable {
    public let isPlayable: Bool
    public let isEnabled: Bool
    public let extendedLanguageTag: String?
    public let languageCode: String?

    public init(
        isPlayable: Bool,
        isEnabled: Bool,
        extendedLanguageTag: String? = nil,
        languageCode: String? = nil
    ) {
        self.isPlayable = isPlayable
        self.isEnabled = isEnabled
        self.extendedLanguageTag = extendedLanguageTag
        self.languageCode = languageCode
    }
}

/// Platform-neutral description of a native player track (e.g. `AVMediaSelectionOption`)
/// used for deterministic matching against Plex `MediaStream` metadata.
public struct MediaTrackDescriptor: Sendable, Hashable {
    public let id: String
    public let index: Int
    public let displayName: String
    public let rawDisplayName: String
    public let languageCode: String?
    public let isForced: Bool
    public let isSDH: Bool

    public init(
        id: String,
        index: Int,
        displayName: String,
        rawDisplayName: String? = nil,
        languageCode: String? = nil,
        isForced: Bool = false,
        isSDH: Bool = false
    ) {
        self.id = id
        self.index = index
        self.displayName = displayName
        self.rawDisplayName = rawDisplayName ?? displayName
        self.languageCode = languageCode
        self.isForced = isForced
        self.isSDH = isSDH
    }

    /// Selects the single active playable raw audio track to expose when `AVMediaSelectionGroup`
    /// `.audible` is absent or empty, preserving its original 0-based container audio track index
    /// (`av-audio-track-<rawIndex>`) so downstream stream matching never collapses a non-zero
    /// active track onto stream 0.
    ///
    /// `AVPlayerPlaybackEngine.selectAudioTrack(id:)` can only switch options inside an `.audible`
    /// media selection group. Exposing non-enabled secondary raw tracks would allow native audio
    /// matching to silently no-op instead of falling back to server HLS audio remux.
    public static func fallbackAudioTracks(
        from rawTracks: [RawAudioTrackSnapshot],
        locale: Locale = .current
    ) -> [MediaTrackDescriptor] {
        let indexedPlayable = rawTracks.enumerated().filter { $0.element.isPlayable }
        guard let (rawIndex, active) = indexedPlayable.first(where: { $0.element.isEnabled })
            ?? indexedPlayable.first
        else {
            return []
        }
        let extendedTag = active.extendedLanguageTag?
            .trimmingCharacters(in: .whitespacesAndNewlines)
        let isoCode = active.languageCode?
            .trimmingCharacters(in: .whitespacesAndNewlines)
        let languageCode = [extendedTag, isoCode]
            .compactMap { $0 }
            .first { !$0.isEmpty && $0.lowercased() != "und" }
        let title = languageCode.flatMap { locale.localizedString(forIdentifier: $0) }
            ?? languageCode
            ?? "Audio \(rawIndex + 1)"
        return [
            MediaTrackDescriptor(
                id: "av-audio-track-\(rawIndex)",
                index: rawIndex,
                displayName: title,
                rawDisplayName: title,
                languageCode: languageCode,
                isForced: false,
                isSDH: false
            ),
        ]
    }
}

/// Matches a Plex `MediaStream` to a native player track by exact stream index, SDH/accessibility,
/// forced flag, display title, and normalized language/script rather than picking the first
/// same-language track blindly.
public enum MediaStreamMatcher {
    public static func match(
        stream: MediaStream,
        in tracks: [MediaTrackDescriptor],
        plexStreams: [MediaStream]
    ) -> MediaTrackDescriptor? {
        guard !tracks.isEmpty else { return nil }

        if stream.kind == .audio {
            return matchAudio(stream: stream, in: tracks, plexStreams: plexStreams)
        }

        // 1. Flag compatibility is mandatory for subtitles (forced and SDH must match).
        let flagCompatible: [MediaTrackDescriptor] = tracks.filter { track in
            if stream.kind == .subtitle {
                return track.isForced == stream.forced && track.isSDH == stream.isSDH
            }
            return true
        }
        let embeddedStreams: [MediaStream] = plexStreams.filter { candidate in
            if candidate.kind == .subtitle {
                return candidate.key == nil && !candidate.isImageSubtitle
            }
            return true
        }
        if flagCompatible.isEmpty {
            // AVFoundation omits `.describesMusicAndSoundForAccessibility` on many MP4 `mov_text`
            // SDH tracks even though the track is present in `legibleGroup`. Allow SDH matching
            // ONLY via exact title or exact 1-to-1 positional count alignment (never mis-selecting
            // a lone non-SDH track when the SDH track is genuinely absent).
            if stream.kind == .subtitle && stream.isSDH {
                let forcedCompatible = tracks.filter { $0.isForced == stream.forced }
                let desiredNames = candidateNames(for: stream)
                if !desiredNames.isEmpty {
                    let titleHits = forcedCompatible.filter { track in
                        let names = [track.rawDisplayName, track.displayName].map(normalize)
                        return desiredNames.contains { names.contains($0) }
                            && languageCompatible(stream: stream, track: track)
                    }
                    if titleHits.count == 1 {
                        return titleHits[0]
                    }
                }
                if embeddedStreams.count == tracks.count,
                   let relativeIdx = embeddedStreams.firstIndex(where: { $0.id == stream.id }),
                   tracks.indices.contains(relativeIdx) {
                    let indexed = tracks[relativeIdx]
                    if indexed.isForced == stream.forced
                        && languageCompatible(stream: stream, track: indexed)
                        && scriptCompatible(stream: stream, track: indexed) {
                        return indexed
                    }
                }
                let sameLangPlex = embeddedStreams.filter {
                    $0.kind == .subtitle
                        && $0.forced == stream.forced
                        && sameNormalizedLanguage($0, stream)
                        && scriptHint(for: $0) == scriptHint(for: stream)
                }
                let sameLangTracks = forcedCompatible.filter {
                    languageMatchesStrictly(stream: stream, track: $0)
                        && scriptCompatible(stream: stream, track: $0)
                }
                if sameLangPlex.count == sameLangTracks.count,
                   let groupIdx = sameLangPlex.firstIndex(where: { $0.id == stream.id }),
                   sameLangTracks.indices.contains(groupIdx) {
                    return sameLangTracks[groupIdx]
                }
            }
            return nil
        }

        // 2. Exact title / display-name match among flag-compatible tracks.
        let desiredNames = candidateNames(for: stream)
        if !desiredNames.isEmpty {
            let exactTitleMatches = flagCompatible.filter { track in
                let trackNames = [track.rawDisplayName, track.displayName].map(normalize)
                let nameHit = desiredNames.contains { desired in
                    trackNames.contains(desired)
                }
                return nameHit && languageCompatible(stream: stream, track: track)
            }
            if exactTitleMatches.count == 1 {
                return exactTitleMatches[0]
            }
        }

        // 3. Exact stream index alignment when embedded Plex streams correspond 1-to-1 with tracks.
        if embeddedStreams.count == tracks.count,
           let relativeIdx = embeddedStreams.firstIndex(where: { $0.id == stream.id }),
           tracks.indices.contains(relativeIdx) {
            let indexed = tracks[relativeIdx]
            let flagsMatch = stream.kind != .subtitle || (indexed.isForced == stream.forced && indexed.isSDH == stream.isSDH)
            if flagsMatch && languageCompatible(stream: stream, track: indexed) && scriptCompatible(stream: stream, track: indexed) {
                return indexed
            }
        }

        // 4. Filter by normalized language + script among flag-compatible tracks.
        let languageMatches = flagCompatible.filter { track in
            languageMatchesStrictly(stream: stream, track: track) && scriptCompatible(stream: stream, track: track)
        }
        if languageMatches.count == 1 {
            // If the Plex stream carries a distinct non-generic title (e.g. Commentary), make sure
            // we do not match an unrelated single track unless it matches or has no conflicting title.
            if let streamTitle = stream.title?.trimmingCharacters(in: .whitespacesAndNewlines),
               !streamTitle.isEmpty,
               !isGenericLanguageTitle(streamTitle, stream: stream) {
                let candidate = languageMatches[0]
                let normTitle = normalize(streamTitle)
                let trackMatchesTitle = normalize(candidate.rawDisplayName).contains(normTitle)
                    || normalize(candidate.displayName).contains(normTitle)
                if trackMatchesTitle {
                    return candidate
                }
                return nil
            }
            return languageMatches[0]
        }

        // 5. Multiple tracks share language + flags: disambiguate by explicit title or relative rank.
        if languageMatches.count > 1 {
            if let streamTitle = stream.title?.trimmingCharacters(in: .whitespacesAndNewlines),
               !streamTitle.isEmpty {
                let normTitle = normalize(streamTitle)
                let titleMatches = languageMatches.filter {
                    normalize($0.rawDisplayName).contains(normTitle) || normalize($0.displayName).contains(normTitle)
                }
                if titleMatches.count == 1 {
                    return titleMatches[0]
                }
            }

            let sameGroupPlex = embeddedStreams.filter { peer in
                peer.kind == stream.kind
                    && (stream.kind != .subtitle || (peer.forced == stream.forced && peer.isSDH == stream.isSDH))
                    && sameNormalizedLanguage(peer, stream)
                    && scriptHint(for: peer) == scriptHint(for: stream)
            }
            if sameGroupPlex.count == languageMatches.count,
               let groupIndex = sameGroupPlex.firstIndex(where: { $0.id == stream.id }),
               languageMatches.indices.contains(groupIndex) {
                return languageMatches[groupIndex]
            }
        }

        return nil
    }

    /// Deterministic 1-to-1 audio matcher guaranteeing two distinct Plex audio streams never collide
    /// onto the same native AVPlayer audio track.
    private static func matchAudio(
        stream: MediaStream,
        in tracks: [MediaTrackDescriptor],
        plexStreams: [MediaStream]
    ) -> MediaTrackDescriptor? {
        var plexAudio = plexStreams.filter { $0.kind == .audio }
        if !plexAudio.contains(where: { $0.id == stream.id }) {
            plexAudio.append(stream)
        }
        let assignments = assignAudioTracks(plexAudio: plexAudio, nativeTracks: tracks)
        return assignments[stream.id]
    }

    private static func assignAudioTracks(
        plexAudio: [MediaStream],
        nativeTracks: [MediaTrackDescriptor]
    ) -> [Int: MediaTrackDescriptor] {
        // When AVFoundation lacks an `.audible` media selection group, `fallbackAudioTracks`
        // exposes only the single active non-switchable raw container audio track at its
        // original 0-based audio track index (`av-audio-track-<rawIndex>`). On multi-track
        // assets, match it ONLY to `plexAudio[fallbackTrack.index]` when compatible, never
        // silently collapsing a non-zero active track onto `plexAudio[0]`.
        if nativeTracks.count == 1,
           let fallbackTrack = nativeTracks.first,
           fallbackTrack.id.hasPrefix("av-audio-track-"),
           plexAudio.count > 1 {
            guard plexAudio.indices.contains(fallbackTrack.index) else {
                return [:]
            }
            let candidate = plexAudio[fallbackTrack.index]
            let codecSupported = candidate.codec.map { DecoderProfile.avFoundation.supportsAudioCodec($0) } ?? true
            guard codecSupported,
                  languageCompatible(stream: candidate, track: fallbackTrack),
                  scriptCompatible(stream: candidate, track: fallbackTrack)
            else {
                return [:]
            }
            return [candidate.id: fallbackTrack]
        }

        var assigned: [Int: MediaTrackDescriptor] = [:]
        var usedTrackIDs: Set<String> = []

        // Pass 1a: Unambiguous 1-to-1 exact non-generic title / display-name match.
        assignUniqueAudioMatches(
            plexAudio: plexAudio,
            nativeTracks: nativeTracks,
            assigned: &assigned,
            usedTrackIDs: &usedTrackIDs
        ) { stream, track in
            guard languageCompatible(stream: stream, track: track),
                  scriptCompatible(stream: stream, track: track),
                  titleMatchesIfDistinct(stream: stream, track: track)
            else { return false }
            let desiredNames = nonGenericCandidateNames(for: stream)
            guard !desiredNames.isEmpty else { return false }
            let trackNames = [track.rawDisplayName, track.displayName].map(normalize)
            return desiredNames.contains { trackNames.contains($0) }
        }

        // Pass 1b: Unambiguous 1-to-1 non-generic title substring match (e.g. Commentary).
        assignUniqueAudioMatches(
            plexAudio: plexAudio,
            nativeTracks: nativeTracks,
            assigned: &assigned,
            usedTrackIDs: &usedTrackIDs
        ) { stream, track in
            guard languageCompatible(stream: stream, track: track),
                  scriptCompatible(stream: stream, track: track),
                  let normTitle = nonGenericTitle(for: stream)
            else { return false }
            return normalize(track.rawDisplayName).contains(normTitle)
                || normalize(track.displayName).contains(normTitle)
        }

        // Pass 1c: Unambiguous 1-to-1 accessibility or channel layout disambiguator match.
        assignUniqueAudioMatches(
            plexAudio: plexAudio,
            nativeTracks: nativeTracks,
            assigned: &assigned,
            usedTrackIDs: &usedTrackIDs
        ) { stream, track in
            guard languageMatchesStrictly(stream: stream, track: track),
                  scriptCompatible(stream: stream, track: track),
                  titleMatchesIfDistinct(stream: stream, track: track)
            else { return false }
            let trackAD = audioAccessibilityHint(for: track)
            let streamAD = audioAccessibilityHint(for: stream)
            if trackAD {
                return streamAD
            }
            if streamAD {
                return false
            }
            if let trackChannel = audioChannelHint(for: track) {
                return audioChannelHint(for: stream) == trackChannel
            }
            return false
        }

        // Pass 2: Exact 1-to-1 positional index alignment when Plex and native expose equal counts.
        if plexAudio.count == nativeTracks.count {
            for index in plexAudio.indices {
                let stream = plexAudio[index]
                let track = nativeTracks[index]
                guard assigned[stream.id] == nil, !usedTrackIDs.contains(track.id) else { continue }
                guard languageCompatible(stream: stream, track: track),
                      scriptCompatible(stream: stream, track: track),
                      audioAccessibilityHint(for: track) == audioAccessibilityHint(for: stream)
                else { continue }
                if let trackChannel = audioChannelHint(for: track),
                   let streamChannel = audioChannelHint(for: stream),
                   trackChannel != streamChannel {
                    continue
                }
                assigned[stream.id] = track
                usedTrackIDs.insert(track.id)
            }
        }

        // Pass 3: Same-language ordinal position matching among remaining unassigned streams and
        // remaining unused native tracks. Never allows two Plex streams to collide on one track.
        var orderedGroupKeys: [String] = []
        var plexGroups: [String: [MediaStream]] = [:]
        for stream in plexAudio where assigned[stream.id] == nil {
            let langKey = canonicalLanguage(code: stream.languageCode, name: stream.language)
                ?? normalize(stream.language ?? "")
            guard !langKey.isEmpty else { continue }
            let groupKey = "\(langKey)|\(scriptHint(for: stream) ?? "")"
            if plexGroups[groupKey] == nil {
                orderedGroupKeys.append(groupKey)
            }
            plexGroups[groupKey, default: []].append(stream)
        }

        for groupKey in orderedGroupKeys {
            guard let groupPlex = plexGroups[groupKey], let representative = groupPlex.first else {
                continue
            }
            let groupNative = nativeTracks.filter { track in
                !usedTrackIDs.contains(track.id)
                    && languageMatchesStrictly(stream: representative, track: track)
                    && scriptCompatible(stream: representative, track: track)
            }
            let isNativelySupported: (MediaStream) -> Bool = { stream in
                stream.codec.map { DecoderProfile.avFoundation.supportsAudioCodec($0) } ?? true
            }
            let orderedGroupPlex: [MediaStream] = if groupPlex.count > groupNative.count {
                groupPlex.filter(isNativelySupported) + groupPlex.filter { !isNativelySupported($0) }
            } else {
                groupPlex
            }
            for (ordinal, peer) in orderedGroupPlex.enumerated() {
                guard groupNative.indices.contains(ordinal) else { break }
                let candidate = groupNative[ordinal]
                guard titleMatchesIfDistinct(stream: peer, track: candidate),
                      audioAccessibilityHint(for: candidate) == audioAccessibilityHint(for: peer)
                else { continue }
                if let trackChannel = audioChannelHint(for: candidate),
                   let streamChannel = audioChannelHint(for: peer),
                   trackChannel != streamChannel {
                    continue
                }
                assigned[peer.id] = candidate
                usedTrackIDs.insert(candidate.id)
            }
        }

        return assigned
    }

    private static func assignUniqueAudioMatches(
        plexAudio: [MediaStream],
        nativeTracks: [MediaTrackDescriptor],
        assigned: inout [Int: MediaTrackDescriptor],
        usedTrackIDs: inout Set<String>,
        predicate: (MediaStream, MediaTrackDescriptor) -> Bool
    ) {
        let unassignedStreams = plexAudio.filter { assigned[$0.id] == nil }
        let unusedTracks = nativeTracks.filter { !usedTrackIDs.contains($0.id) }
        guard !unassignedStreams.isEmpty, !unusedTracks.isEmpty else { return }

        var streamToTracks: [Int: [MediaTrackDescriptor]] = [:]
        var trackToStreamCount: [String: Int] = [:]

        for stream in unassignedStreams {
            let matches = unusedTracks.filter { predicate(stream, $0) }
            guard !matches.isEmpty else { continue }
            streamToTracks[stream.id] = matches
            for track in matches {
                trackToStreamCount[track.id, default: 0] += 1
            }
        }

        for stream in unassignedStreams {
            guard let matches = streamToTracks[stream.id],
                  matches.count == 1,
                  let onlyTrack = matches.first,
                  trackToStreamCount[onlyTrack.id] == 1
            else { continue }
            assigned[stream.id] = onlyTrack
            usedTrackIDs.insert(onlyTrack.id)
        }
    }

    private static func nonGenericTitle(for stream: MediaStream) -> String? {
        guard let rawTitle = stream.title?.trimmingCharacters(in: .whitespacesAndNewlines),
              !rawTitle.isEmpty,
              !isGenericLanguageTitle(rawTitle, stream: stream)
        else { return nil }
        return normalize(rawTitle)
    }

    private static func titleMatchesIfDistinct(stream: MediaStream, track: MediaTrackDescriptor) -> Bool {
        guard let normTitle = nonGenericTitle(for: stream) else { return true }
        return normalize(track.rawDisplayName).contains(normTitle)
            || normalize(track.displayName).contains(normTitle)
    }

    private static func nonGenericCandidateNames(for stream: MediaStream) -> [String] {
        candidateNames(for: stream).filter { !isGenericLanguageTitle($0, stream: stream) }
    }

    private static func audioAccessibilityHint(for stream: MediaStream) -> Bool {
        if stream.isSDH { return true }
        let combined = [stream.title, stream.displayTitle, stream.extendedDisplayTitle]
            .compactMap { $0 }
            .joined(separator: " ")
        return mentionsAudioDescription(combined)
    }

    private static func audioAccessibilityHint(for track: MediaTrackDescriptor) -> Bool {
        if track.isSDH { return true }
        return mentionsAudioDescription("\(track.rawDisplayName) \(track.displayName)")
    }

    private static func mentionsAudioDescription(_ text: String) -> Bool {
        let lower = text.lowercased()
        return lower.contains("audio description")
            || lower.contains("descriptive")
            || lower.contains("visually impaired")
            || lower.contains("(ad)")
            || lower.contains("[ad]")
    }

    private static func audioChannelHint(for stream: MediaStream) -> String? {
        if let channels = stream.channels {
            switch channels {
            case 1: return "1.0"
            case 2: return "2.0"
            case 6: return "5.1"
            case 8: return "7.1"
            default: return "\(channels)ch"
            }
        }
        let combined = [stream.title, stream.displayTitle, stream.extendedDisplayTitle]
            .compactMap { $0 }
            .joined(separator: " ")
        return audioChannelHint(in: combined)
    }

    private static func audioChannelHint(for track: MediaTrackDescriptor) -> String? {
        audioChannelHint(in: "\(track.rawDisplayName) \(track.displayName)")
    }

    private static func audioChannelHint(in text: String) -> String? {
        let lower = text.lowercased()
        let tokens = Set(lower.split { !$0.isLetter && !$0.isNumber && $0 != "." }.map(String.init))
        if tokens.contains("7.1") || tokens.contains("8ch") { return "7.1" }
        if tokens.contains("5.1") || tokens.contains("6ch") { return "5.1" }
        if tokens.contains("2.0") || tokens.contains("stereo") || tokens.contains("2ch") { return "2.0" }
        if tokens.contains("1.0") || tokens.contains("mono") || tokens.contains("1ch") { return "1.0" }
        return nil
    }

    private static func candidateNames(for stream: MediaStream) -> [String] {
        var names: [String] = []
        for raw in [stream.title, stream.displayTitle, stream.extendedDisplayTitle, stream.label] {
            guard let raw else { continue }
            let norm = normalize(raw)
            if !norm.isEmpty && !names.contains(norm) {
                names.append(norm)
            }
        }
        return names
    }

    private static func normalize(_ value: String) -> String {
        value.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
    }

    private static let genericLanguageNames: Set<String> = [
        "english", "spanish", "español", "french", "français", "german", "deutsch",
        "italian", "italiano", "portuguese", "português", "russian", "japanese",
        "korean", "chinese", "arabic", "hindi", "dutch", "swedish", "norwegian",
        "danish", "finnish", "polish", "turkish", "czech", "hungarian", "greek",
        "hebrew", "thai", "vietnamese", "indonesian", "ukrainian", "romanian",
        "undetermined", "unknown",
    ]

    private static func isGenericLanguageTitle(_ title: String, stream: MediaStream) -> Bool {
        let norm = normalize(title)
        if let lang = stream.language, normalize(lang) == norm { return true }
        if let code = stream.languageCode, normalize(code) == norm { return true }
        if genericLanguageNames.contains(norm) { return true }
        return norm == "sdh" || norm == "forced" || norm == "default"
    }

    private static func languageCompatible(stream: MediaStream, track: MediaTrackDescriptor) -> Bool {
        guard let streamLang = canonicalLanguage(code: stream.languageCode, name: stream.language),
              let trackLang = canonicalLanguage(code: track.languageCode, name: track.rawDisplayName)
        else { return true }
        return streamLang == trackLang
    }

    private static func languageMatchesStrictly(stream: MediaStream, track: MediaTrackDescriptor) -> Bool {
        if let streamLang = canonicalLanguage(code: stream.languageCode, name: stream.language),
           let trackLang = canonicalLanguage(code: track.languageCode, name: track.rawDisplayName) {
            return streamLang == trackLang
        }
        if let language = stream.language, !language.isEmpty {
            return track.rawDisplayName.localizedCaseInsensitiveContains(language)
                || track.displayName.localizedCaseInsensitiveContains(language)
        }
        return false
    }

    private static func sameNormalizedLanguage(_ a: MediaStream, _ b: MediaStream) -> Bool {
        let la = canonicalLanguage(code: a.languageCode, name: a.language)
        let lb = canonicalLanguage(code: b.languageCode, name: b.language)
        if let la, let lb { return la == lb }
        return normalize(a.language ?? "") == normalize(b.language ?? "")
    }

    private static func scriptCompatible(stream: MediaStream, track: MediaTrackDescriptor) -> Bool {
        let streamScript = scriptHint(for: stream)
        let trackScript = scriptHint(code: track.languageCode, text: "\(track.rawDisplayName) \(track.displayName)")
        if let streamScript, let trackScript {
            return streamScript == trackScript
        }
        return true
    }

    private static func scriptHint(for stream: MediaStream) -> String? {
        let combined = [stream.title, stream.displayTitle, stream.extendedDisplayTitle, stream.language]
            .compactMap { $0 }
            .joined(separator: " ")
        return scriptHint(code: stream.languageCode, text: combined)
    }

    private static func scriptHint(code: String?, text: String) -> String? {
        let lowerCode = code?.lowercased() ?? ""
        let lowerText = text.lowercased()
        if lowerCode.contains("hans") || lowerCode.contains("-cn") || lowerCode.contains("-sg")
            || lowerText.contains("simplified") || lowerText.contains("hans") {
            return "hans"
        }
        if lowerCode.contains("hant") || lowerCode.contains("-tw") || lowerCode.contains("-hk")
            || lowerText.contains("traditional") || lowerText.contains("hant") {
            return "hant"
        }
        return nil
    }

    private static let iso639_2To1: [String: String] = [
        "eng": "en", "spa": "es", "fre": "fr", "fra": "fr", "ger": "de", "deu": "de",
        "ita": "it", "por": "pt", "rus": "ru", "jpn": "ja", "kor": "ko",
        "zho": "zh", "chi": "zh", "ara": "ar", "hin": "hi", "dut": "nl", "nld": "nl",
        "swe": "sv", "nor": "no", "dan": "da", "fin": "fi", "pol": "pl", "tur": "tr",
        "cze": "cs", "ces": "cs", "hun": "hu", "gre": "el", "ell": "el", "heb": "he",
        "tha": "th", "vie": "vi", "ind": "id", "ukr": "uk", "rum": "ro", "ron": "ro",
    ]

    private static func canonicalLanguage(code: String?, name: String?) -> String? {
        if let code, !code.isEmpty {
            let primary = code.lowercased().split(whereSeparator: { $0 == "-" || $0 == "_" }).first.map(String.init) ?? code.lowercased()
            if let mapped = iso639_2To1[primary] { return mapped }
            if primary.count == 2 { return primary }
            return primary
        }
        guard let name, !name.isEmpty else { return nil }
        let lower = name.lowercased()
        if lower.contains("english") { return "en" }
        if lower.contains("spanish") || lower.contains("español") { return "es" }
        if lower.contains("french") || lower.contains("français") { return "fr" }
        if lower.contains("german") || lower.contains("deutsch") { return "de" }
        if lower.contains("japanese") { return "ja" }
        if lower.contains("korean") { return "ko" }
        if lower.contains("chinese") || lower.contains("mandarin") || lower.contains("cantonese") { return "zh" }
        if lower.contains("italian") { return "it" }
        if lower.contains("portuguese") { return "pt" }
        return nil
    }
}

public struct MediaPart: Codable, Sendable, Hashable {
    public let id: Int?
    public let key: String
    public let container: String?
    public let duration: Double?
    /// Path of the file on the server.
    public let file: String?
    /// Bytes.
    public let size: Double?
    public fileprivate(set) var streams: [MediaStream]?

    enum CodingKeys: String, CodingKey {
        case id, key, container, duration, file, size
        case streams = "Stream"
    }

    public init(
        id: Int? = nil,
        key: String,
        container: String? = nil,
        duration: Double? = nil,
        file: String? = nil,
        size: Double? = nil,
        streams: [MediaStream]? = nil
    ) {
        self.id = id
        self.key = key
        self.container = container
        self.duration = duration
        self.file = file
        self.size = size
        self.streams = streams
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        // Library parts number their id; a tuned channel's part sends it as text.
        id = c.decodeOptionalFlexibleInt(forKey: .id)
        key = try c.decode(String.self, forKey: .key)
        container = try c.decodeIfPresent(String.self, forKey: .container)
        duration = try c.decodeIfPresent(Double.self, forKey: .duration)
        file = try c.decodeIfPresent(String.self, forKey: .file)
        size = try c.decodeIfPresent(Double.self, forKey: .size)
        // Captions built into the video come without an id. They cannot be picked, and `Lenient` leaves them out.
        streams = try c.decodeIfPresent([MediaStream].self, forKey: .streams)
    }
}

/// One `Media` entry of a Plex item. EPG grid entries also carry channel and airing fields.
public struct MediaInfo: Codable, Sendable, Hashable {
    public let container: String?
    public let duration: Double?
    public let videoCodec: String?
    /// `high 10` or `main 10`, as Plex names it.
    public let videoProfile: String?
    public let audioCodec: String?
    public let width: Int?
    public let height: Int?
    public let bitrate: Double?
    /// `1080`, `4k` or `sd`, as Plex names it.
    public let videoResolution: String?
    /// `24p`, as Plex names it.
    public let videoFrameRate: String?
    public let audioChannels: Int?
    public let channelIdentifier: String?
    public let channelTitle: String?
    public let channelCallSign: String?
    public let beginsAt: Int?
    public let endsAt: Int?
    public let onAir: Bool?
    fileprivate var listedParts: [MediaPart]?

    /// Files or streams to play. Guide airings list none; a channel has one only once it is tuned.
    public var parts: [MediaPart] { listedParts ?? [] }

    enum CodingKeys: String, CodingKey {
        case container, duration, videoCodec, videoProfile, audioCodec, width, height, bitrate
        case videoResolution, videoFrameRate, audioChannels
        case channelIdentifier, channelTitle, channelCallSign, beginsAt, endsAt, onAir
        case listedParts = "Part"
    }
}

/// A named credit or genre on an item. Cast entries also carry the character and a photo.
public struct MediaTag: Codable, Sendable, Hashable {
    public let tag: String
    public let role: String?
    public let thumb: String?
    /// The listing parameter for everything with this tag, such as `actor=5`.
    public let filter: String?
    private let id: LenientNumber?

    /// The server's number for a member of a cast, by which it lists what else they are in.
    public var personID: String? {
        if let match = filter?.wholeMatch(of: /actor=(\d{1,20})/) { return String(match.1) }
        return id?.value.map { String($0.whole) }
    }

    public init(tag: String, role: String? = nil, thumb: String? = nil, filter: String? = nil) {
        self.tag = tag
        self.role = role
        self.thumb = thumb
        self.filter = filter
        id = nil
    }
}

/// A display-only number Plex sends as a number or a numeric string depending on version.
/// Anything else reads as absent, so it never costs the item it belongs to.
struct LenientNumber: Codable, Sendable, Hashable {
    let value: Double?

    init(_ value: Double?) { self.value = value }

    init(from decoder: Decoder) throws {
        let c = try decoder.singleValueContainer()
        value = (try? c.decode(Double.self)) ?? (try? c.decode(String.self)).flatMap(Double.init)
    }

    func encode(to encoder: Encoder) throws {
        var c = encoder.singleValueContainer()
        if let value { try c.encode(value) } else { try c.encodeNil() }
    }
}

/// One of an item's pictures, by what it is for (`coverPoster`, `background`, `clearLogo`).
struct MediaImage: Codable, Hashable, Sendable {
    let type: String
    let url: String
}

/// A chapter of a movie or episode.
public struct MediaChapter: Codable, Hashable, Sendable, Identifiable {
    public let index: Int
    public let title: String?
    public let startMs: UInt64
    public let thumb: String?

    public var id: UInt64 { startMs }
    /// Files often leave chapters unnamed.
    public var label: String { title.flatMap { $0.isEmpty ? nil : $0 } ?? "Chapter \(index)" }

    enum CodingKeys: String, CodingKey {
        case index, thumb
        case title = "tag"
        case startMs = "startTimeOffset"
    }
}

/// A Plex library section ID, sent as a number or a numeric string depending on the endpoint.
public struct SectionID: Codable, Sendable, Hashable {
    public let key: String

    public init(_ key: String) { self.key = key }

    public init(from decoder: Decoder) throws {
        let c = try decoder.singleValueContainer()
        if let number = try? c.decode(Int.self) { key = String(number) } else { key = try c.decode(String.self) }
    }

    public func encode(to encoder: Encoder) throws {
        var c = encoder.singleValueContainer()
        try c.encode(key)
    }
}

/// A Plex metadata item: movie, show, season, episode, artist, album, track, photo, clip or channel.
public struct MediaItem: Codable, Sendable, Hashable, Identifiable {
    public let ratingKey: String
    public let key: String
    /// Agent GUID such as `plex://movie/5d776...`; links the item to its Discover entry.
    public let guid: String?
    public let type: String
    public let title: String
    public let summary: String?
    public let thumb: String?
    public let art: String?
    public let year: Int?
    public let contentRating: String?
    /// Critic and audience scores out of 10.
    private let rawRating: LenientNumber?
    private let rawAudienceRating: LenientNumber?
    public let index: Int?
    public let parentIndex: Int?
    public let duration: Double?
    public private(set) var viewOffset: Double?
    public private(set) var viewCount: Int?
    public let lastViewedAt: Int?
    /// Unix seconds the item was added to its library; drives Recently Added ordering.
    public let addedAt: Int?
    public let parentTitle: String?
    public let grandparentTitle: String?
    public let parentRatingKey: String?
    public let grandparentRatingKey: String?
    public let parentThumb: String?
    public let grandparentThumb: String?
    public let grandparentArt: String?
    /// The library the item is in. Plex sends these on an item's own metadata and on most hubs.
    public let librarySectionID: SectionID?
    public let librarySectionTitle: String?
    private let rawChildCount: LenientNumber?
    public let leafCount: Int?
    public private(set) var viewedLeafCount: Int?
    public private(set) var media: [MediaInfo]?
    public let markers: [MediaMarker]?
    public let genres: [MediaTag]?
    /// Credits come only with an item's own `/library/metadata/{id}`, never on list rows.
    public let directors: [MediaTag]?
    public let cast: [MediaTag]?
    private let images: [MediaImage]?
    private let rawChapters: [MediaChapter]?
    private let rawPlaylistItemID: LenientNumber?

    public var id: String { ratingKey }

    enum CodingKeys: String, CodingKey {
        case ratingKey, key, guid, type, title, summary, thumb, art, year, index, parentIndex, duration, viewOffset
        case contentRating
        case rawRating = "rating"
        case rawAudienceRating = "audienceRating"
        case viewCount, lastViewedAt, addedAt
        case parentTitle, grandparentTitle, parentRatingKey, grandparentRatingKey
        case parentThumb, grandparentThumb, grandparentArt, leafCount, viewedLeafCount
        case librarySectionID, librarySectionTitle
        case rawChildCount = "childCount"
        case media = "Media"
        case markers = "Marker"
        case genres = "Genre"
        case directors = "Director"
        case cast = "Role"
        case images = "Image"
        case rawChapters = "Chapter"
        case rawPlaylistItemID = "playlistItemID"
    }

    /// Only what names this and says where it belongs. Its files and all else are the server's to tell again.
    public func outlined() -> MediaItem {
        let kept: Set<CodingKeys> = [
            .ratingKey, .key, .type, .title, .thumb, .art, .year, .index, .parentIndex, .duration, .viewOffset, .parentTitle,
            .grandparentTitle, .parentRatingKey, .grandparentRatingKey, .parentThumb, .grandparentThumb, .grandparentArt, .librarySectionID,
        ]
        guard let data = try? JSONEncoder().encode(self), let all = try? JSONDecoder().decode([String: JSONValue].self, from: data),
              let few = try? JSONEncoder().encode(all.filter { CodingKeys(stringValue: $0.key).map(kept.contains) ?? false }),
              let item = try? JSONDecoder().decode(MediaItem.self, from: few)
        else { return self }
        return item
    }

    /// The title drawn as artwork, on a transparent ground. Movies and shows only.
    public var titleArtPath: String? { images?.first { $0.type == "clearLogo" }?.url }
    /// Chapters in order; only on an item's own metadata, and only when its file has them.
    public var chapters: [MediaChapter] { rawChapters ?? [] }
    public var rating: Double? { rawRating?.value }
    public var audienceRating: Double? { rawAudienceRating?.value }
    public var childCount: Int? { rawChildCount?.value?.whole }
    /// Its place in the playlist it was listed from, which a title can be in twice.
    public var playlistItemID: Int? { rawPlaylistItemID?.value?.whole }
    /// Tells the entries of a playlist apart.
    public var playlistPlace: String { playlistItemID.map { "entry \($0)" } ?? ratingKey }

    public enum Playable: Sendable, Equatable {
        case video
        case audio
        case image
        case live
    }

    public var firstPart: (media: MediaInfo, part: MediaPart)? {
        guard let media = media?.first, let part = media.parts.first else { return nil }
        return (media, part)
    }

    /// Fully watched: every episode of a show or season played, or a played movie or episode with
    /// no resume point. Plex also counts plays on partly watched shows, so `viewCount` never
    /// decides for an item with a `leafCount`.
    public var isWatched: Bool {
        if let leafCount, leafCount > 0 { return (viewedLeafCount ?? 0) >= leafCount }
        return (viewCount ?? 0) > 0 && (viewOffset ?? 0) <= 0
    }

    /// True when the item has any recorded watch progress (in progress, partially watched
    /// container, or fully watched), so "Mark Unwatched" applies.
    public var hasWatchProgress: Bool {
        isWatched || (viewOffset ?? 0) > 0 || (viewCount ?? 0) > 0 || (viewedLeafCount ?? 0) > 0
    }

    /// Whether Plex tracks watched state for this item, so "Mark Watched" and "Mark Unwatched" apply.
    public var tracksWatchedState: Bool {
        switch type {
        case "movie", "episode", "clip": playable == .video
        case "show", "season": true
        default: false
        }
    }

    public enum Mark: Sendable, Equatable { case watched, unwatched }

    /// The one mark a menu offers: a title begun but not finished is still to be watched. Its own
    /// page has a check for that beside the menu, which can then still take back a title only begun.
    public func markOffered(onOwnPage: Bool) -> Mark? {
        guard tracksWatchedState else { return nil }
        if onOwnPage { return hasWatchProgress && !isWatched ? .unwatched : nil }
        return isWatched ? .unwatched : .watched
    }

    /// This item as Plex reports it once marked watched or unwatched. Both clear the resume point.
    public func markingWatched(_ watched: Bool) -> MediaItem {
        var copy = self
        copy.viewOffset = nil
        copy.viewCount = watched ? max(1, viewCount ?? 0) : nil
        copy.viewedLeafCount = leafCount.map { watched ? $0 : 0 }
        return copy
    }

    /// This item with `choice` as the streams of its first file.
    public func selecting(_ choice: StreamChoice) -> MediaItem {
        guard let streams = firstPart?.part.streams else { return self }
        var copy = self
        copy.media?[0].listedParts?[0].streams = streams.map { stream in
            var stream = stream
            switch stream.kind {
            case .audio: stream.selected = stream.id == choice.audioID
            case .subtitle: stream.selected = stream.id == choice.subtitleID
            case .video, .other: break
            }
            return stream
        }
        return copy
    }

    /// This item without its resume point; watched state is otherwise unchanged.
    public func clearingResumePoint() -> MediaItem {
        var copy = self
        copy.viewOffset = nil
        return copy
    }

    /// Whether Play always starts this from the beginning. Music libraries hold spoken books too,
    /// whose place is worth keeping.
    public var isShortSong: Bool { type == "track" && (duration ?? 0) < 20 * 60 * 1000 }

    /// The same item with the place this device keeps for it, which its server has not heard of.
    public func placed(at kept: OfflinePlaybackProgress?) -> MediaItem {
        guard let kept else { return self }
        if kept.isAtEnd { return markingWatched(true) }
        var copy = self
        copy.viewOffset = Double(kept.positionMs)
        return copy
    }

    /// Where Play goes on from, or 0. `saved` is a place this device still has to tell the server.
    public func placeMs(saved: UInt64? = nil) -> UInt64 {
        isShortSong ? 0 : saved ?? UInt64(max(0, viewOffset ?? 0).whole)
    }

    /// What the button that starts this says.
    public var playVerb: String { placeMs() > 0 ? "Resume" : "Play" }

    /// How far along this is; `nil` when there is nothing to go on with.
    public var progressFraction: Double? {
        guard placeMs() > 0, let duration, duration > 0 else { return nil }
        return min(1, Double(placeMs()) / duration)
    }

    public var streams: [MediaStream] {
        firstPart?.part.streams ?? []
    }

    public var audioStreams: [MediaStream] {
        streams.filter { $0.kind == .audio }
    }

    public var subtitleStreams: [MediaStream] {
        streams.filter { $0.kind == .subtitle }
    }

    /// Concise hero metadata line (e.g. `"Silo · S1 · E1"` for episodes or `"1970 · 2h 24m"` for movies).
    public var heroMetadataLine: String? {
        switch type {
        case "episode":
            var parts: [String] = []
            if let show = grandparentTitle, !show.isEmpty {
                parts.append(show)
            }
            if let code = episodeCode {
                parts.append(code)
            }
            if parts.isEmpty, let runtime = runtimeLabel {
                parts.append(runtime)
            }
            return parts.isEmpty ? nil : parts.joined(separator: " · ")
        case "movie", "clip":
            var parts: [String] = []
            if let year { parts.append(String(year)) }
            if let runtime = runtimeLabel { parts.append(runtime) }
            return parts.isEmpty ? nil : parts.joined(separator: " · ")
        case "show":
            var parts: [String] = []
            if let year { parts.append(String(year)) }
            if let leafCount, leafCount > 0 {
                parts.append("\(leafCount) \(leafCount == 1 ? "episode" : "episodes")")
            }
            return parts.isEmpty ? nil : parts.joined(separator: " · ")
        case "album", "track":
            var parts: [String] = []
            if let artist = grandparentTitle ?? parentTitle, !artist.isEmpty {
                parts.append(artist)
            }
            if let year { parts.append(String(year)) }
            return parts.isEmpty ? nil : parts.joined(separator: " · ")
        default:
            return year.map(String.init)
        }
    }

    /// Returns the intro or credits marker covering `positionMs`, if any.
    public func activeMarker(at positionMs: UInt64) -> MediaMarker? {
        markers?.first { $0.contains(positionMs: positionMs) && ($0.kind == .intro || $0.kind == .credits) }
    }

    /// How this item plays, or `nil` for containers such as shows, seasons and albums.
    public var playable: Playable? {
        guard firstPart != nil else { return nil }
        switch type {
        case "movie", "episode", "clip": return isLive ? .live : .video
        case "track": return .audio
        case "photo": return .image
        case "channel": return .live
        default: return nil
        }
    }

    /// A live session a real PMS opened by tuning a channel.
    var isTunedSession: Bool { key.hasPrefix("/livetv/sessions/") }

    var isLive: Bool {
        if type == "channel" || isTunedSession { return true }
        guard let found = firstPart else { return false }
        // EPG grid entries carry airing windows and play the tuner's live HLS stream.
        if found.media.onAir == true || found.media.beginsAt != nil { return true }
        let container = (found.part.container ?? found.media.container ?? "").lowercased()
        let isHLS = container == "m3u8" || found.part.key.hasSuffix(".m3u8")
        return isHLS && duration == nil
    }
}

/// Live TV channel from a DVR lineup. Plex lineups may omit `title`; `displayName` always has a label.
public struct LiveChannel: Codable, Sendable, Equatable, Identifiable {
    public let id: String
    public let title: String?
    public let callSign: String?
    public let vcn: String?
    public let thumb: String?

    /// Its name as viewers know it, else its call sign, number or identifier, whichever the lineup has.
    public var displayName: String { title ?? callSign ?? vcn ?? id }

    public init(id: String, title: String? = nil, callSign: String? = nil, vcn: String? = nil, thumb: String? = nil) {
        self.id = id
        self.title = title
        self.callSign = callSign
        self.vcn = vcn
        self.thumb = thumb
    }

    enum CodingKeys: String, CodingKey {
        case id, key, identifier, title, callSign, vcn, channelVcn, thumb
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        let title = try c.decodeIfPresent(String.self, forKey: .title)
        let callSign = try c.decodeIfPresent(String.self, forKey: .callSign)
        let vcn = try c.decodeIfPresent(String.self, forKey: .vcn)
            ?? c.decodeIfPresent(String.self, forKey: .channelVcn)
        let explicitID = try c.decodeIfPresent(String.self, forKey: .id)
            ?? c.decodeIfPresent(String.self, forKey: .key)
            ?? c.decodeIfPresent(String.self, forKey: .identifier)
        guard let id = explicitID ?? title ?? callSign ?? vcn else {
            throw DecodingError.dataCorrupted(.init(
                codingPath: c.codingPath,
                debugDescription: "Live TV channel has no id, key, identifier, title, callSign or vcn"
            ))
        }
        self.id = id
        self.title = title
        self.callSign = callSign
        self.vcn = vcn
        self.thumb = try c.decodeIfPresent(String.self, forKey: .thumb)
    }

    public func encode(to encoder: Encoder) throws {
        var c = encoder.container(keyedBy: CodingKeys.self)
        try c.encode(id, forKey: .id)
        try c.encodeIfPresent(title, forKey: .title)
        try c.encodeIfPresent(callSign, forKey: .callSign)
        try c.encodeIfPresent(vcn, forKey: .vcn)
        try c.encodeIfPresent(thumb, forKey: .thumb)
    }
}

/// Tuner device attached to a DVR.
public struct Tuner: Codable, Sendable, Equatable {
    public let key: String
    public let title: String?
    public let status: String?
    public let tuners: String?
}

/// A Plex DVR. `epgIdentifier` is absent on DVRs without guide data (antenna-only setups).
public struct DVR: Codable, Sendable, Equatable {
    public let key: String
    public let epgIdentifier: String?
    public let lineup: String
    public let devices: [Tuner]?

    enum CodingKeys: String, CodingKey {
        case key, epgIdentifier, lineup
        case devices = "Device"
    }
}

/// A channel Plex tuned for this device. It holds one of the server's tuners until it is reported stopped.
public struct TunedSession: Sendable, Equatable {
    public let item: MediaItem
    /// What the tune, the stream and every report call it.
    public let id: String
    public let server: VerifiedServer

    public init(item: MediaItem, id: String, server: VerifiedServer) {
        self.item = item
        self.id = id
        self.server = server
    }
}

/// Every DVR a server has, and the channels of all of them.
public struct LiveTVLineup: Sendable, Equatable {
    public let dvrs: [DVR]
    public let channels: [LiveChannel]
    private let owners: [LiveChannel.ID: DVR]

    /// A channel two DVRs both carry is listed once, on the first of them.
    public init(_ lineups: [(dvr: DVR, channels: [LiveChannel])]) {
        var owners: [LiveChannel.ID: DVR] = [:]
        var channels: [LiveChannel] = []
        for lineup in lineups {
            for channel in lineup.channels where owners[channel.id] == nil {
                owners[channel.id] = lineup.dvr
                channels.append(channel)
            }
        }
        dvrs = lineups.map(\.dvr)
        self.channels = channels
        self.owners = owners
    }

    /// The DVR that tunes `channel`.
    public func dvr(for channel: LiveChannel.ID) -> DVR? { owners[channel] }
}

/// One program airing on a channel, projected from an EPG grid entry.
public struct EpgAiring: Sendable, Equatable, Identifiable {
    public let id: String
    public let channelIdentifier: String
    public let title: String
    public let beginsAt: Date
    public let endsAt: Date
    public let onAir: Bool
    /// Whether the guide gave real times. Without them the program is on, but how far along it is
    /// nobody knows.
    public let isTimed: Bool
    public let item: MediaItem

    /// A listing longer than this is a filler for a channel without a guide, not a program.
    private static let longestProgram: TimeInterval = 24 * 60 * 60

    private init(_ item: MediaItem, channel: String, begins: Date, ends: Date, onAir: Bool, isExact: Bool) {
        id = "\(channel)-\(Int(begins.timeIntervalSince1970))-\(item.ratingKey)"
        channelIdentifier = channel
        title = item.title
        beginsAt = begins
        endsAt = ends
        self.onAir = onAir
        isTimed = isExact && ends.timeIntervalSince(begins) <= Self.longestProgram
        self.item = item
    }

    /// Every airing of a grid entry. One program can air on several channels, or again later.
    public static func all(gridItem item: MediaItem) -> [EpgAiring] {
        (item.media ?? []).compactMap { media in
            guard let channel = media.channelIdentifier, let begins = media.beginsAt, let ends = media.endsAt, ends > begins else { return nil }
            return EpgAiring(
                item, channel: channel,
                begins: Date(timeIntervalSince1970: TimeInterval(begins)), ends: Date(timeIntervalSince1970: TimeInterval(ends)),
                onAir: media.onAir ?? false, isExact: true
            )
        }
    }

    /// The airings of an `/hubs/onnow/all` entry, which may leave out the times. It then fills the window.
    public static func all(onNowItem item: MediaItem, fallbackStart: Date, fallbackEnd: Date) -> [EpgAiring] {
        let exact = all(gridItem: item)
        guard exact.isEmpty else { return exact }
        guard let media = item.media?.first, let channel = media.channelIdentifier, fallbackEnd > fallbackStart else { return [] }
        return [EpgAiring(item, channel: channel, begins: fallbackStart, ends: fallbackEnd, onAir: media.onAir ?? true, isExact: false)]
    }
}

/// Placement of an airing inside a guide window, in slot units.
public struct EpgCell: Sendable, Equatable {
    public let airing: EpgAiring
    public let startSlot: Double
    public let spanSlots: Double
}

extension EpgAiring {
    public func isOn(at now: Date) -> Bool { beginsAt <= now && now < endsAt }

    /// How far through a program on now is; `nil` before it starts and after it ends.
    public func progress(at now: Date) -> Double? {
        guard isTimed, isOn(at: now) else { return nil }
        return now.timeIntervalSince(beginsAt) / endsAt.timeIntervalSince(beginsAt)
    }

    /// Milliseconds until it ends, while it is on.
    public func remainingMs(at now: Date) -> UInt64? {
        guard isTimed, isOn(at: now) else { return nil }
        return UInt64(max(0, endsAt.timeIntervalSince(now) * 1000).whole)
    }

    /// Wide artwork, best first. The server keeps its own library's; a guide's icon comes from
    /// wherever its maker put it, which the server may not reach.
    public var artworkPaths: [String] {
        let all = [item.art, item.grandparentArt, item.type == "episode" ? item.grandparentThumb : nil, item.thumb, item.grandparentThumb].compactMap { $0 }
        return all.filter { $0.hasPrefix("/") } + all.filter { !$0.hasPrefix("/") }
    }

    /// `22m left` while it is on, else its times, `8:00 PM to 8:30 PM`.
    public func timing(at now: Date) -> String {
        guard isTimed else { return "On now" }
        if isOn(at: now), let left = MediaFormat.duration(ms: endsAt.timeIntervalSince(now) * 1000) { return "\(left) left" }
        let clock = Date.FormatStyle(date: .omitted, time: .shortened)
        return "\(beginsAt.formatted(clock)) to \(endsAt.formatted(clock))"
    }
}

/// What a player calls a channel: the show or movie on it, then the channel and the episode.
public struct LiveTitle: Sendable, Equatable {
    public let title: String
    public let detail: String?

    /// `program` is the guide's. `tuned` is what the tune named, until the guide knows better; Plex
    /// calls a channel without listings an unknown airing, which says less than the channel's name.
    public init(channel: LiveChannel?, program: MediaItem?, tuned: MediaItem?) {
        let name = channel.map { [$0.vcn, $0.displayName].compactMap { $0 }.joined(separator: " ") }
        guard let item = program ?? tuned.flatMap({ $0.title == "Unknown Airing" ? nil : $0 }) else {
            title = name ?? tuned?.title ?? ""
            detail = nil
            return
        }
        title = item.grandparentTitle ?? item.title
        let episode = item.grandparentTitle.map { _ in [item.episodeCode, item.title].compactMap { $0 }.joined(separator: " · ") }
        let line = [name, episode].compactMap { $0 }.joined(separator: " · ")
        detail = line.isEmpty ? nil : line
    }
}

public enum EpgGuide {
    /// Aligns `date` down to the start of its slot (for example `:00` / `:30`).
    public static func windowStart(containing date: Date, slotMinutes: Int) -> Date {
        let slot = TimeInterval(slotMinutes * 60)
        return Date(timeIntervalSince1970: (date.timeIntervalSince1970 / slot).rounded(.down) * slot)
    }

    /// The programs on at `now`. A guide stays on screen long after it was fetched, so the times
    /// decide, not what the server said was on back then.
    public static func onNow(_ airings: [EpgAiring], at now: Date) -> [EpgAiring] {
        airings.filter { $0.isOn(at: now) }
    }

    /// The program on `channel` at `now`.
    public static func airing(on channel: LiveChannel.ID, at now: Date, in airings: [EpgAiring]) -> EpgAiring? {
        airings.first { $0.channelIdentifier == channel && $0.isOn(at: now) }
    }

    /// `fresh`, with the programs that ended since `start` and that it leaves out. Plex drops a
    /// program from its guide once it is over, though its half hour is still on screen.
    public static func refreshed(_ known: [EpgAiring], with fresh: [EpgAiring], from start: Date, at now: Date) -> [EpgAiring] {
        let ended = known.filter { old in
            old.endsAt <= now && old.endsAt > start && !fresh.contains {
                $0.channelIdentifier == old.channelIdentifier && $0.beginsAt < old.endsAt && $0.endsAt > old.beginsAt
            }
        }
        return ended + fresh
    }

    /// Clips airings for one channel to `[start, start + slots * slotMinutes)` in start order.
    public static func row(
        _ airings: [EpgAiring],
        channel: String,
        start: Date,
        slots: Int,
        slotMinutes: Int
    ) -> [EpgCell] {
        let slotSeconds = TimeInterval(slotMinutes * 60)
        let end = start.addingTimeInterval(slotSeconds * Double(slots))
        return airings
            .filter { $0.channelIdentifier == channel && $0.endsAt > start && $0.beginsAt < end }
            .sorted { $0.beginsAt < $1.beginsAt }
            .map { airing in
                let from = max(airing.beginsAt, start)
                let to = min(airing.endsAt, end)
                return EpgCell(
                    airing: airing,
                    startSlot: from.timeIntervalSince(start) / slotSeconds,
                    spanSlots: to.timeIntervalSince(from) / slotSeconds
                )
            }
    }
}

/// What plays, in order: tracks, or movies and episodes, never both. Repeat is for music.
public struct PlayQueue: Sendable, Equatable {
    public enum Repeat: Sendable, Equatable { case off, one, all }

    public private(set) var items: [MediaItem]
    public private(set) var index: Int
    public var repeatMode: Repeat

    /// `nil` when nothing at `index` can queue: photos and Live TV play on their own.
    public init?(items: [MediaItem], startAt index: Int = 0, repeatMode: Repeat = .off) {
        guard items.indices.contains(index), let kind = items[index].playable, kind == .audio || kind == .video else { return nil }
        let playable = items.filter { $0.playable == kind }
        self.items = playable
        self.index = items[..<index].count { $0.playable == kind }
        self.repeatMode = repeatMode
    }

    public var current: MediaItem { items[index] }
    public var upNext: ArraySlice<MediaItem> { items[(index + 1)...] }

    /// Advances after a track ends or the user skips. Returns `false` when the queue is finished.
    public mutating func advance() -> Bool {
        switch repeatMode {
        case .one: return true
        case .all:
            index = (index + 1) % items.count
            return true
        case .off:
            guard index + 1 < items.count else { return false }
            index += 1
            return true
        }
    }

    /// Whether there is something before the current one.
    public var canGoBack: Bool { index > 0 || repeatMode == .all }

    public mutating func previous() {
        index = repeatMode == .all ? (index - 1 + items.count) % items.count : max(0, index - 1)
    }

    /// Adds those of `added` that are the kind playing, right after the current one (`next`) or at the end.
    public mutating func enqueue(_ added: [MediaItem], next: Bool) {
        let kind = current.playable
        items.insert(contentsOf: added.filter { $0.playable == kind }, at: next ? index + 1 : items.count)
    }

    /// Moves to the item `offset` places into `upNext`. Returns `false` when there is none.
    public mutating func jump(toUpNext offset: Int) -> Bool {
        guard offset >= 0, upNext.indices.contains(index + 1 + offset) else { return false }
        index += 1 + offset
        return true
    }

    /// Takes the item `offset` places into `upNext` out of the queue.
    public mutating func removeUpNext(at offset: Int) {
        guard offset >= 0, upNext.indices.contains(index + 1 + offset) else { return }
        items.remove(at: index + 1 + offset)
    }
}

/// Playback state reported to PMS `/:/timeline`.
public enum TimelineState: String, Sendable, Equatable, Codable {
    case playing
    case paused
    case stopped
}

/// Someone search found, in one library. `key` lists what they are in there.
public struct HubPerson: Codable, Sendable, Equatable {
    public let tag: String
    public let key: String
    public let thumb: String?
    public let librarySectionTitle: String?

    /// The server's number for them, by which their page finds everything they are in. Directors have none there.
    var personID: String? {
        key.firstMatch(of: /[?&]actor=(\d{1,20})(?:&|$)/).map { String($0.1) }
    }
}

/// One grouped result hub from `/hubs/search`.
public struct SearchHub: Codable, Sendable, Equatable, Identifiable {
    public let hubIdentifier: String?
    public let type: String?
    public let title: String
    public let size: Int?
    /// Server path of the hub's full list; absent when there is none.
    public let key: String?
    /// Whether the server holds more than `items`.
    public let more: Bool
    public let items: [MediaItem]
    /// People, whom search lists instead of items.
    public let people: [HubPerson]

    /// A copy with `transform` applied to the item `ratingKey`.
    public func updatingItem(_ ratingKey: String, _ transform: (MediaItem) -> MediaItem) -> SearchHub {
        SearchHub(
            hubIdentifier: hubIdentifier, type: type, title: title, size: size, key: key, more: more,
            items: items.map { $0.ratingKey == ratingKey ? transform($0) : $0 }, people: people
        )
    }

    /// Whether the hub's title opens a full grid.
    public var hasFullList: Bool {
        guard let key, !key.isEmpty, !items.isEmpty else { return false }
        return more || (size ?? 0) > items.count
    }

    /// Whether this is a Continue Watching hub, which Home already shows as its own row.
    public var isContinueWatching: Bool {
        guard let hubIdentifier else { return false }
        return [".continue", ".inprogress", "home.ondeck"].contains { hubIdentifier.contains($0) }
    }

    /// Whether this lists playlists, which have a place of their own in their library.
    public var isPlaylists: Bool {
        type == "playlist" || hubIdentifier?.hasPrefix("home.playlists") == true || !items.isEmpty && items.allSatisfy { $0.type == "playlist" }
    }

    public var id: String { hubIdentifier ?? "\(type ?? "hub"):\(title)" }

    public var kind: MediaKind? {
        switch type {
        case "movie": .movies
        case "show", "season", "episode": .tv
        case "artist", "album", "track": .music
        case "photo", "photoalbum": .photos
        case "channel": .liveTV
        default: nil
        }
    }

    enum CodingKeys: String, CodingKey {
        case hubIdentifier, type, title, size, key, more
        case items = "Metadata"
        case people = "Directory"
    }

    public init(hubIdentifier: String? = nil, type: String? = nil, title: String, size: Int? = nil, key: String? = nil, more: Bool = false, items: [MediaItem], people: [HubPerson] = []) {
        self.hubIdentifier = hubIdentifier
        self.type = type
        self.title = title
        self.size = size
        self.key = key
        self.more = more
        self.items = items
        self.people = people
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        hubIdentifier = try c.decodeIfPresent(String.self, forKey: .hubIdentifier)
        type = try c.decodeIfPresent(String.self, forKey: .type)
        title = try c.decodeIfPresent(String.self, forKey: .title) ?? ""
        size = try c.decodeIfPresent(Int.self, forKey: .size)
        key = try c.decodeIfPresent(String.self, forKey: .key)
        more = try c.decodeFlexibleBool(forKey: .more)
        items = try c.decodeIfPresent([MediaItem].self, forKey: .items) ?? []
        people = try c.decodeIfPresent([HubPerson].self, forKey: .people) ?? []
    }
}

/// One paginated slice of a library section.
public struct LibraryPage: Sendable, Equatable {
    /// One for each place in the section from `offset` on; `nil` for a title that cannot be read, which keeps its place.
    public let rows: [MediaItem?]
    public let offset: Int
    public let totalSize: Int

    public var items: [MediaItem] { rows.compactMap { $0 } }
    /// Where the page after this one starts.
    public var next: Int { offset + rows.count }
    public var hasMore: Bool { next < totalSize }

    /// Without a total from the server, a page as long as was `asked` for may have another after it.
    public init(rows: [MediaItem?], offset: Int, totalSize: Int?, asked: Int) {
        self.rows = rows
        self.offset = offset
        let next = offset + rows.count
        self.totalSize = max(next, totalSize ?? (rows.count == asked ? next + 1 : next))
    }
}

/// A section the app presents, with whichever of its items have been looked up.
public struct Library: Sendable, Equatable, Identifiable {
    public let kind: MediaKind
    public let section: LibrarySection
    public let items: [MediaItem]
    public var id: String { section.key }

    /// A copy with `transform` applied to the item `ratingKey`, or `self` when it is not here.
    public func updatingItem(_ ratingKey: String, _ transform: (MediaItem) -> MediaItem) -> Library {
        guard let index = items.firstIndex(where: { $0.ratingKey == ratingKey }) else { return self }
        var updated = items
        updated[index] = transform(updated[index])
        return Library(kind: kind, section: section, items: updated)
    }
}

/// A section whose items could not be looked up.
public struct LibraryFailure: Sendable, Equatable {
    public let title: String
    public let error: PlexError
}

/// Alias matching the cross-platform Plex library namespace.
public typealias PlexLibrary = LibraryClient

/// Plex Media Server library access over a verified endpoint.
public enum LibraryClient {
    static let libraryIdentifier = "com.plexapp.plugins.library"

    private struct Metadata: Decodable {
        struct Container: Decodable {
            let Metadata: Listing<MediaItem>?
        }
        let MediaContainer: Container
    }

    private struct HubMetadata: Decodable {
        struct Container: Decodable {
            let Metadata: Listing<MediaItem>?
            let Hub: Listing<SearchHub>?
        }
        let MediaContainer: Container
    }

    private struct Sections: Decodable {
        struct Container: Decodable { let Directory: Listing<LibrarySection>? }
        let MediaContainer: Container
    }

    private struct DVRs: Decodable {
        struct Container: Decodable { let Dvr: Listing<DVR>? }
        let MediaContainer: Container
    }

    private struct Channels: Decodable {
        struct Container: Decodable { let Channel: Listing<LiveChannel>? }
        let MediaContainer: Container
    }

    /// `POST /livetv/dvrs/{dvr}/channels/{channel}/tune` answers with the tuned session item,
    /// nested under `MediaSubscription[].MediaGrabOperation[].Metadata` (or a flat `Metadata`).
    private struct Tuned: Decodable {
        struct GrabOperation: Decodable { let Metadata: MediaItem? }
        struct Subscription: Decodable { let MediaGrabOperation: [GrabOperation]? }
        struct Container: Decodable {
            let MediaSubscription: [Subscription]?
            let Metadata: [MediaItem]?
            /// Why nothing was tuned; the status is still 200.
            let message: String?
        }
        let MediaContainer: Container

        var item: MediaItem? {
            MediaContainer.MediaSubscription?
                .lazy
                .compactMap { $0.MediaGrabOperation?.lazy.compactMap(\.Metadata).first }
                .first
                ?? MediaContainer.Metadata?.first
        }
    }

    private static func get<T: Decodable>(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        _ op: String,
        path: String,
        query: [(String, String)] = [],
        as type: T.Type
    ) async throws(PlexError) -> T {
        let url = try PlexURL.server(server.uri, key: path, items: query, operation: op)
        return try await ctx.json(op, url: url, as: type, token: server.accessToken)
    }

    public static func sections(_ ctx: PlexContext, _ server: VerifiedServer) async throws(PlexError) -> [LibrarySection] {
        try await get(ctx, server, "List library sections", path: "/library/sections", as: Sections.self)
            .MediaContainer.Directory?.elements ?? []
    }

    /// Everything of `type` in a library with `person` in it, newest first.
    static func titles(
        _ ctx: PlexContext, _ server: VerifiedServer, in section: LibrarySection, ofType type: Int, with person: String
    ) async throws(PlexError) -> [MediaItem] {
        try await get(
            ctx, server, "List what person \(person) is in",
            path: "/library/sections/\(PlexURL.encodePathSegment(section.key))/all",
            query: [("type", String(type)), ("actor", person), ("sort", "originallyAvailableAt:desc")],
            as: Metadata.self
        ).MediaContainer.Metadata?.elements ?? []
    }

    /// Every song of an artist, album after album.
    public static func songs(_ ctx: PlexContext, _ server: VerifiedServer, by artist: String) async throws(PlexError) -> [MediaItem] {
        try await get(
            ctx, server, "List the songs of \(artist)",
            path: "/library/metadata/\(PlexURL.encodePathSegment(artist))/allLeaves",
            as: Metadata.self
        ).MediaContainer.Metadata?.elements ?? []
    }

    public static func children(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        of ratingKey: String,
        includeMarkers: Bool = true
    ) async throws(PlexError) -> [MediaItem] {
        let query: [(String, String)] = includeMarkers ? [("includeMarkers", "1")] : []
        return try await get(
            ctx, server, "List children of \(ratingKey)",
            path: "/library/metadata/\(PlexURL.encodePathSegment(ratingKey))/children",
            query: query,
            as: Metadata.self
        ).MediaContainer.Metadata?.elements ?? []
    }

    /// Full metadata for one ratingKey, requesting intro/credits markers and stream info.
    public static func metadata(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        ratingKey: String,
        includeMarkers: Bool = true
    ) async throws(PlexError) -> MediaItem {
        try await item(
            ctx,
            server,
            key: "/library/metadata/\(PlexURL.encodePathSegment(ratingKey))",
            includeMarkers: includeMarkers
        )
    }

    /// One item by metadata key, for example the one a Watch Together room points at.
    public static func item(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        key: String,
        includeMarkers: Bool = true
    ) async throws(PlexError) -> MediaItem {
        let query: [(String, String)] = includeMarkers ? [("includeMarkers", "1"), ("includeChapters", "1")] : []
        let op = "Load \(key)"
        let listed = try await get(ctx, server, op, path: key, query: query, as: Metadata.self).MediaContainer.Metadata
        if let found = listed?.elements.first { return found }
        guard let listed, !listed.rows.isEmpty else { throw .itemNotFound(key: key, server: server.name) }
        // It is there, which must not read as gone.
        throw .decoding(operation: op, url: try PlexURL.server(server.uri, key: key, operation: op).absoluteString, reason: "the title has no number, name or type")
    }

    /// Continue Watching hub (`/hubs/continueWatching`). Supports both flat `Metadata` and nested `Hub` responses.
    public static func continueWatching(_ ctx: PlexContext, _ server: VerifiedServer) async throws(PlexError) -> [MediaItem] {
        let container = try await get(
            ctx, server, "Load Continue Watching",
            path: "/hubs/continueWatching",
            as: HubMetadata.self
        ).MediaContainer
        if let direct = container.Metadata {
            return direct.elements
        }
        return container.Hub?.elements.flatMap(\.items) ?? []
    }

    /// Clears an item's resume point so it leaves Continue Watching
    /// (`PUT /actions/removeFromContinueWatching?ratingKey=...`). Watched state is unchanged.
    public static func removeFromContinueWatching(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        ratingKey: String
    ) async throws(PlexError) {
        let op = "Remove \(ratingKey) from Continue Watching"
        let url = try PlexURL.server(
            server.uri,
            key: "/actions/removeFromContinueWatching",
            items: [("ratingKey", ratingKey)],
            operation: op
        )
        _ = try await ctx.send(op, .put, url: url, token: server.accessToken)
    }

    /// Curated hubs for one library section (`GET /hubs/sections/{key}?count=n`), such as
    /// Continue Watching and Recently Added in that library. Empty hubs are dropped.
    public static func sectionHubs(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        sectionKey: String,
        count: Int = 12
    ) async throws(PlexError) -> [SearchHub] {
        let hubs = try await get(
            ctx, server, "Load hubs for library section \(sectionKey)",
            path: "/hubs/sections/\(PlexURL.encodePathSegment(sectionKey))",
            query: [("count", String(max(1, count)))],
            as: HubMetadata.self
        ).MediaContainer.Hub?.elements ?? []
        return hubs.filter { !$0.title.isEmpty && !$0.items.isEmpty }
    }

    /// How many of each kind a server is asked for.
    private static let searchLimit = 20

    /// Global search across all library hubs (`/hubs/search?query=...`). Plex leaves collections out
    /// unless asked for them, and lists three of each kind unless asked for more.
    public static func search(_ ctx: PlexContext, _ server: VerifiedServer, query: String) async throws(PlexError) -> [SearchHub] {
        let trimmed = query.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return [] }
        let hubs = try await get(
            ctx, server, "Search \(server.name)",
            path: "/hubs/search",
            query: [("query", trimmed), ("limit", String(searchLimit)), ("includeCollections", "1")],
            as: HubMetadata.self
        ).MediaContainer.Hub?.elements ?? []
        return hubs.filter { !$0.items.isEmpty || !$0.people.isEmpty }
    }

    /// Reports playback progress to PMS (`/:/timeline`).
    public static func timeline(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        ratingKey: String,
        state: TimelineState,
        timeMs: UInt64,
        durationMs: UInt64
    ) async throws(PlexError) {
        let op = "Update playback timeline for \(ratingKey)"
        let url = try PlexURL.server(
            server.uri,
            key: "/:/timeline",
            items: [
                ("ratingKey", ratingKey),
                ("key", "/library/metadata/\(PlexURL.encode(ratingKey))"),
                ("identifier", libraryIdentifier),
                ("state", state.rawValue),
                ("time", String(timeMs)),
                ("duration", String(durationMs)),
            ],
            operation: op
        )
        _ = try await ctx.send(op, .get, url: url, token: server.accessToken)
    }

    /// Marks an item as watched (`/:/scrobble`).
    public static func scrobble(_ ctx: PlexContext, _ server: VerifiedServer, ratingKey: String) async throws(PlexError) {
        let op = "Mark \(ratingKey) watched"
        let url = try PlexURL.server(
            server.uri,
            key: "/:/scrobble",
            items: [
                ("identifier", libraryIdentifier),
                ("key", ratingKey),
            ],
            operation: op
        )
        _ = try await ctx.send(op, .get, url: url, token: server.accessToken)
    }

    /// Marks an item as unwatched (`/:/unscrobble`).
    public static func unscrobble(_ ctx: PlexContext, _ server: VerifiedServer, ratingKey: String) async throws(PlexError) {
        let op = "Mark \(ratingKey) unwatched"
        let url = try PlexURL.server(
            server.uri,
            key: "/:/unscrobble",
            items: [
                ("identifier", libraryIdentifier),
                ("key", ratingKey),
            ],
            operation: op
        )
        _ = try await ctx.send(op, .get, url: url, token: server.accessToken)
    }

    /// Persists active audio/subtitle stream selection on a Plex media part (`PUT /library/parts/{partID}`).
    /// Pass `subtitleStreamID: 0` to turn subtitles off.
    public static func selectStreams(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        partID: Int,
        audioStreamID: Int? = nil,
        subtitleStreamID: Int? = nil
    ) async throws(PlexError) {
        var items: [(String, String)] = []
        if let audioStreamID { items.append(("audioStreamID", String(audioStreamID))) }
        if let subtitleStreamID { items.append(("subtitleStreamID", String(subtitleStreamID))) }
        guard !items.isEmpty else { return }
        // A file split into parts keeps one choice for all of them.
        items.append(("allParts", "1"))
        let op = "Select media streams for part \(partID)"
        let url = try PlexURL.server(
            server.uri,
            key: "/library/parts/\(partID)",
            items: items,
            operation: op
        )
        _ = try await ctx.send(op, .put, url: url, token: server.accessToken)
    }

    /// Stops an active PMS universal transcode session (`GET /video/:/transcode/universal/stop?session=<id>`).
    public static func stopTranscode(
        _ ctx: PlexContext,
        server: VerifiedServer,
        session: String
    ) async throws(PlexError) {
        let trimmed = session.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return }
        let op = "Stop transcode session \(trimmed)"
        let url = try PlexURL.server(
            server.uri,
            key: "/video/:/transcode/universal/stop",
            items: [("session", trimmed)],
            operation: op
        )
        _ = try await ctx.send(op, .get, url: url, token: server.accessToken)
    }

    /// Every section Multiplex presents. Their items stay on the server until something asks for
    /// them; ones already looked up in `known` are kept.
    public static func libraries(_ ctx: PlexContext, _ server: VerifiedServer, keeping known: [Library] = []) async throws(PlexError) -> [Library] {
        try await sections(ctx, server).compactMap { section in
            guard let kind = MediaKind(sectionType: section.type) else { return nil }
            return Library(kind: kind, section: section, items: known.first { $0.id == section.key }?.items ?? [])
        }
    }

    /// Guids per lookup, which keeps its URL near 3 KB, well under what servers accept.
    private static let guidsPerRequest = 50

    /// `libraries` holding the movies and shows that carry one of `guids`, looked up by guid
    /// rather than by listing whole libraries. One that fails is listed in `failures` and keeps the
    /// items it had.
    public static func withTitles(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        _ libraries: [Library],
        guids: Set<String>
    ) async -> (libraries: [Library], failures: [LibraryFailure]) {
        let results = await withTaskGroup(of: (Int, Result<Library, PlexError>).self) { group in
            for (offset, library) in libraries.enumerated() where library.kind == .movies || library.kind == .tv {
                group.addTask {
                    do throws(PlexError) {
                        let found = try await titles(ctx, server, in: library.section, guids: guids)
                        return (offset, .success(Library(kind: library.kind, section: library.section, items: found)))
                    } catch {
                        return (offset, .failure(error))
                    }
                }
            }
            var collected: [(Int, Result<Library, PlexError>)] = []
            for await result in group { collected.append(result) }
            return collected
        }
        var updated = libraries
        var failures: [LibraryFailure] = []
        for (offset, result) in results {
            switch result {
            case let .success(library): updated[offset] = library
            case let .failure(error): failures.append(LibraryFailure(title: libraries[offset].section.title, error: error))
            }
        }
        return (updated, failures)
    }

    private static func titles(_ ctx: PlexContext, _ server: VerifiedServer, in section: LibrarySection, guids: Set<String>) async throws(PlexError) -> [MediaItem] {
        let wanted = guids.sorted()
        var found: [MediaItem] = []
        for start in stride(from: 0, to: wanted.count, by: guidsPerRequest) {
            let batch = wanted[start..<min(start + guidsPerRequest, wanted.count)]
            let answer = try await get(
                ctx, server, "Find Watchlist titles in \(section.title)",
                path: "/library/sections/\(PlexURL.encodePathSegment(section.key))/all",
                // Plex reads a comma as "or".
                query: [("guid", batch.joined(separator: ","))],
                as: Metadata.self
            ).MediaContainer.Metadata?.elements ?? []
            // Matched again here: a server that ignores the filter answers with the whole section.
            found += answer.filter { item in item.guid.map(batch.contains) ?? false }
        }
        return found
    }

    public static func dvrs(_ ctx: PlexContext, _ server: VerifiedServer) async throws(PlexError) -> [DVR] {
        try await get(ctx, server, "List DVRs", path: "/livetv/dvrs", as: DVRs.self).MediaContainer.Dvr?.elements ?? []
    }

    /// Channels through the DVR lineup, using Plex's `/livetv/epg/channels` endpoint.
    public static func channels(_ ctx: PlexContext, _ server: VerifiedServer, dvr: DVR) async throws(PlexError) -> [LiveChannel] {
        try await get(
            ctx, server, "List channels for DVR \(dvr.key)",
            path: "/livetv/epg/channels",
            query: [("lineup", dvr.lineup)],
            as: Channels.self
        ).MediaContainer.Channel?.elements ?? []
    }

    /// The channels of every DVR; `nil` without one. A DVR that fails hides only its own.
    public static func lineup(_ ctx: PlexContext, _ server: VerifiedServer) async throws(PlexError) -> LiveTVLineup? {
        let dvrs = try await dvrs(ctx, server)
        guard !dvrs.isEmpty else { return nil }
        var lineups: [(dvr: DVR, channels: [LiveChannel])] = []
        var failure: PlexError?
        for dvr in dvrs {
            do throws(PlexError) {
                lineups.append((dvr, try await channels(ctx, server, dvr: dvr)))
            } catch {
                failure = failure ?? error
            }
        }
        if lineups.isEmpty, let failure { throw failure }
        return LiveTVLineup(lineups)
    }

    /// What airs on every channel of `lineup` in `[start, end)`. A DVR whose guide fails hides only its own.
    public static func guide(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        lineup: LiveTVLineup,
        from start: Date,
        to end: Date
    ) async throws(PlexError) -> [EpgAiring] {
        var airings: [EpgAiring] = []
        var failure: PlexError?
        var answered = false
        for dvr in lineup.dvrs {
            do throws(PlexError) {
                let listed = try await guide(ctx, server, dvr: dvr, from: start, to: end)
                // Two DVRs can use one name for different channels.
                airings += listed.filter { lineup.dvr(for: $0.channelIdentifier).map { $0 == dvr } ?? true }
                answered = true
            } catch {
                failure = failure ?? error
            }
        }
        if !answered, let failure { throw failure }
        return airings
    }

    /// Path of the Plex tune request for `channel` on `dvr`.
    /// PMS answers a tune once the tuner delivers, which can take well over ten seconds.
    private static let tuneTimeout: Duration = .seconds(30)

    public static func tunePath(dvr: DVR, channel: LiveChannel) -> String {
        "/livetv/dvrs/\(PlexURL.encodePathSegment(dvr.key))/channels/\(PlexURL.encodePathSegment(channel.id))/tune"
    }

    /// Tunes `channel` on `dvr` (`POST /livetv/dvrs/{dvr}/channels/{channel}/tune`) and returns
    /// the live session item to hand to the player.
    public static func tune(_ ctx: PlexContext, _ server: VerifiedServer, dvr: DVR, channel: LiveChannel, id: String = UUID().uuidString) async throws(PlexError) -> TunedSession {
        let op = "Tune \(channel.displayName) on DVR \(dvr.key)"
        let path = tunePath(dvr: dvr, channel: channel)
        let url = try PlexURL.server(server.uri, key: path, operation: op)
        // Playback and its reports name the tune's own identifier, so Plex knows whose tuner to free.
        let headers = ["X-Plex-Session-Identifier": id]
        let tuned: Tuned
        do throws(PlexError) {
            tuned = try await ctx.json(op, .post, url: url, as: Tuned.self, token: server.accessToken, timeout: tuneTimeout, headers: headers)
        } catch where error.isTransient && !Task.isCancelled {
            // A disk waking up can outlast one request. Plex hands the same device the same session,
            // so asking again takes no second tuner.
            tuned = try await ctx.json(op, .post, url: url, as: Tuned.self, token: server.accessToken, timeout: tuneTimeout, headers: headers)
        }
        guard let item = tuned.item else {
            throw .tuneRefused(channel: channel.displayName, server: server.name, reason: tuned.MediaContainer.message)
        }
        return TunedSession(item: item, id: id, server: server)
    }

    /// Tells Plex how `session` is doing. `stopped` frees its tuner, which Plex otherwise holds for
    /// minutes after the last viewer is gone.
    public static func timeline(
        _ ctx: PlexContext,
        session: TunedSession,
        state: TimelineState,
        timeMs: UInt64,
        durationMs: UInt64
    ) async throws(PlexError) {
        let op = "Update playback of \(session.item.title)"
        let url = try PlexURL.server(
            session.server.uri,
            key: "/:/timeline",
            items: [
                ("ratingKey", session.item.ratingKey),
                ("key", session.item.key),
                ("state", state.rawValue),
                ("time", String(timeMs)),
                ("duration", String(durationMs)),
            ],
            operation: op
        )
        _ = try await ctx.send(op, .get, url: url, token: session.server.accessToken, headers: ["X-Plex-Session-Identifier": session.id])
    }

    /// Downloads an external sidecar subtitle stream (WebVTT or SRT) from a verified server.
    public static func subtitleText(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        streamKey: String
    ) async throws(PlexError) -> String {
        let op = "Load subtitle stream"
        let url = try PlexURL.server(server.uri, key: streamKey, operation: op)
        let response = try await ctx.send(
            op,
            .get,
            url: url,
            token: server.accessToken,
            accept: "text/vtt, text/plain, application/x-subrip, */*"
        )
        return String(decoding: response.body, as: UTF8.self)
    }

    /// EPG grid airings overlapping `[start, end)`. Preserves literal colons in `epgIdentifier`
    /// (such as `tv.plex.providers.epg.xmltv:73`) and falls back to `/{epgIdentifier}/hubs/onnow/all`
    /// when `/grid` returns empty or HTTP 404.
    public static func guide(
        _ ctx: PlexContext,
        _ server: VerifiedServer,
        dvr: DVR,
        from start: Date,
        to end: Date
    ) async throws(PlexError) -> [EpgAiring] {
        let trimmedIdentifier = dvr.epgIdentifier?.trimmingCharacters(in: CharacterSet(charactersIn: "/")) ?? ""
        // DVRs without guide data have no EPG provider to ask; the channel list still tunes.
        guard !trimmedIdentifier.isEmpty else { return [] }
        let provider = PlexURL.encodePathSegment(trimmedIdentifier)
        let gridAirings: [EpgAiring]
        do throws(PlexError) {
            let items = try await get(
                ctx, server, "Load guide for DVR \(dvr.key)",
                path: "/\(provider)/grid",
                query: [
                    // Movies and episodes; `1` alone leaves every TV channel blank.
                    ("type", "1,4"),
                    ("beginsAt<", String(Int(end.timeIntervalSince1970))),
                    ("endsAt>", String(Int(start.timeIntervalSince1970))),
                ],
                as: Metadata.self
            ).MediaContainer.Metadata?.elements ?? []
            gridAirings = items.flatMap(EpgAiring.all(gridItem:))
        } catch let .httpStatus(_, _, status) where status == 403 || status == 404 {
            gridAirings = []
        } catch {
            throw error
        }
        if !gridAirings.isEmpty {
            return gridAirings
        }
        do throws(PlexError) {
            let onNow = try await get(
                ctx, server, "Load On Now guide for DVR \(dvr.key)",
                path: "/\(provider)/hubs/onnow/all",
                as: HubMetadata.self
            ).MediaContainer
            let fallbackItems = onNow.Metadata?.elements ?? onNow.Hub?.elements.flatMap(\.items) ?? []
            return fallbackItems.flatMap {
                EpgAiring.all(onNowItem: $0, fallbackStart: start, fallbackEnd: end)
            }
        } catch let .httpStatus(_, _, status) where status == 403 || status == 404 {
            return []
        } catch .decoding {
            return []
        } catch {
            throw error
        }
    }

    /// Server-side image transcode; works for posters, stills, album art and photos.
    ///
    /// - Parameter isBackground: Whether it stands behind a page. A mosaic is blurred there: Plex draws one of four
    ///   posters for a playlist, a library or a collection without a picture of its own, too busy to read words over.
    public static func imageURL(
        _ server: VerifiedServer, path: String, width: Int, height: Int, isBackground: Bool = false
    ) throws(PlexError) -> URL {
        var items = [
            ("width", String(width)),
            ("height", String(height)),
            ("minSize", "1"),
            ("upscale", "1"),
            ("url", path),
            ("X-Plex-Token", server.accessToken),
        ]
        if isBackground, path.contains("/composite/") { items.append(("blur", "100")) }
        return try PlexURL.make(server.uri, path: "/photo/:/transcode", items: items, operation: "Build image URL")
    }
}
