import Foundation
import Testing
@testable import MultiplexCore

@Suite("Track metadata presentation and copy feedback")
struct TrackAndCopyFeedbackTests {
    @Test func copyFeedbackStateTracksGenerationAndGuardsStaleTimers() {
        var state = CopyFeedbackState()
        #expect(!state.isCopied)
        #expect(state.toastMessage == nil)
        #expect(state.copiedText == nil)
        #expect(CopyFeedbackState.defaultDurationMs == 2_000)
        #expect(CopyFeedbackState.defaultToastMessage == "Invite link copied")

        let first = state.markCopied(text: "https://multiplex.gg/r/room-1")
        #expect(first == 1)
        #expect(state.isCopied)
        #expect(state.copiedText == "https://multiplex.gg/r/room-1")
        #expect(state.toastMessage == "Invite link copied")

        // Rapid second tap advances generation; expiring the first timer must NOT clear fresh feedback.
        let second = state.markCopied(text: "https://multiplex.gg/r/room-2")
        #expect(second == 2)
        let staleExpired = state.expire(generation: first)
        #expect(!staleExpired)
        #expect(state.isCopied)
        #expect(state.copiedText == "https://multiplex.gg/r/room-2")
        #expect(state.toastMessage == "Invite link copied")

        // Matching generation clears cleanly.
        let currentExpired = state.expire(generation: second)
        #expect(currentExpired)
        #expect(!state.isCopied)
        #expect(state.copiedText == nil)
        #expect(state.toastMessage == nil)

        // Expiring again is a safe no-op.
        let repeatedExpired = state.expire(generation: second)
        #expect(!repeatedExpired)

        // Leaving a room resets immediately.
        let third = state.markCopied(text: "https://multiplex.gg/r/room-3")
        state.reset()
        #expect(!state.isCopied)
        #expect(state.toastMessage == nil)
        let afterResetExpired = state.expire(generation: third)
        #expect(!afterResetExpired)
    }

    @Test func deepLinkInviteURLRoundTripsAndRejectsEmptyRoomIDs() throws {
        #expect(MultiplexDeepLink.inviteURL(forRoomID: "") == nil)
        #expect(MultiplexDeepLink.inviteURL(forRoomID: "   \n") == nil)
        #expect(MultiplexDeepLink.inviteText(forRoomID: "  ") == nil)

        let url = try #require(MultiplexDeepLink.inviteURL(forRoomID: "  wt-room-42 "))
        #expect(url.absoluteString == "https://multiplex.gg/r/wt-room-42")
        #expect(MultiplexDeepLink(url: url) == .room(id: "wt-room-42"))
        #expect(MultiplexDeepLink.inviteText(forRoomID: "wt-room-42") == "https://multiplex.gg/r/wt-room-42")
    }

    @Test func audioTracksDisambiguateByCodecChannelsTitleAndDefaultWithoutRawNumbers() {
        let streams = [
            MediaStream(id: 1, streamType: 2, codec: "aac", language: "English", displayTitle: "English", channels: 2, isDefault: true),
            MediaStream(id: 2, streamType: 2, codec: "eac3", language: "English", displayTitle: "English", channels: 6),
            MediaStream(id: 3, streamType: 2, codec: "dca", language: "English", displayTitle: "English", channels: 6),
            MediaStream(id: 4, streamType: 2, codec: "truehd", language: "English", displayTitle: "English", channels: 8),
            MediaStream(id: 5, streamType: 2, codec: "aac", language: "English", displayTitle: "English", title: "Director's Commentary", channels: 2),
        ]

        let labels = MediaStream.disambiguatedLabels(for: streams)
        #expect(labels[1] == "English (AAC, Stereo)")
        #expect(labels[2] == "English (EAC3, 5.1)")
        #expect(labels[3] == "English (DTS, 5.1)")
        #expect(labels[4] == "English (TrueHD, 7.1)")
        #expect(labels[5] == "English (Director's Commentary, AAC, Stereo)")
        #expect(labels.values.allSatisfy { !$0.contains("#") })

        let rows = MediaStream.trackPresentations(for: streams)
        #expect(rows[1] == .init(title: "English", detail: "AAC · Stereo"))
        #expect(rows[2] == .init(title: "English", detail: "EAC3 · 5.1"))
        #expect(rows[3] == .init(title: "English", detail: "DTS · 5.1"))
        #expect(rows[4] == .init(title: "English", detail: "TrueHD · 7.1"))
        #expect(rows[5] == .init(title: "English", detail: "Director's Commentary · AAC · Stereo"))
    }

    @Test func audioLabelsAvoidDuplicateCodecOrChannelMetadata() {
        let streams = [
            MediaStream(id: 10, streamType: 2, codec: "dca", language: "English", displayTitle: "English (DTS 5.1)", channels: 6),
            MediaStream(id: 11, streamType: 2, codec: "aac", language: "English", displayTitle: "English (AAC 2.0)", channels: 2),
            MediaStream(id: 12, streamType: 2, codec: "pcm_s16le", language: "English", displayTitle: "English", channels: 1),
        ]

        let rows = MediaStream.trackPresentations(for: streams)
        #expect(rows[10] == .init(title: "English (DTS 5.1)", detail: nil))
        #expect(rows[11] == .init(title: "English (AAC 2.0)", detail: nil))
        #expect(rows[12] == .init(title: "English", detail: "PCM · Mono"))
    }

    @Test func regionalAndScriptTagsDisambiguateWithoutRawNumbers() {
        let streams = [
            MediaStream(id: 20, streamType: 3, codec: "srt", language: "Chinese", languageCode: "zh-Hans", displayTitle: "Chinese"),
            MediaStream(id: 21, streamType: 3, codec: "srt", language: "Chinese", languageCode: "zh-Hant", displayTitle: "Chinese"),
            MediaStream(id: 22, streamType: 3, codec: "srt", language: "Portuguese", languageCode: "pt-BR", displayTitle: "Portuguese"),
            MediaStream(id: 23, streamType: 3, codec: "srt", language: "Portuguese", languageCode: "pt-PT", displayTitle: "Portuguese"),
            MediaStream(id: 24, streamType: 3, codec: "srt", language: "Spanish", languageCode: "es-419", displayTitle: "Spanish"),
            MediaStream(id: 25, streamType: 3, codec: "srt", language: "Spanish", languageCode: "es-ES", displayTitle: "Spanish"),
        ]

        let labels = MediaStream.disambiguatedLabels(for: streams)
        #expect(labels[20] == "Chinese (Simplified)")
        #expect(labels[21] == "Chinese (Traditional)")
        #expect(labels[22] == "Portuguese (Brazil)")
        #expect(labels[23] == "Portuguese (Portugal)")
        #expect(labels[24] == "Spanish (Latin America)")
        #expect(labels[25] == "Spanish (Spain)")
        #expect(labels.values.allSatisfy { !$0.contains("#") })

        let rows = MediaStream.trackPresentations(for: streams)
        #expect(rows[20] == .init(title: "Chinese", detail: "Simplified · SRT"))
        #expect(rows[21] == .init(title: "Chinese", detail: "Traditional · SRT"))
        #expect(rows[22] == .init(title: "Portuguese", detail: "Brazil · SRT"))
        #expect(rows[23] == .init(title: "Portuguese", detail: "Portugal · SRT"))
    }

    @Test func defaultFlagDisambiguatesOtherwiseIdenticalStreams() {
        let streams = [
            MediaStream(id: 30, streamType: 2, codec: "aac", language: "Japanese", displayTitle: "Japanese", channels: 2, isDefault: true),
            MediaStream(id: 31, streamType: 2, codec: "aac", language: "Japanese", displayTitle: "Japanese", channels: 2, isDefault: false),
        ]

        let labels = MediaStream.disambiguatedLabels(for: streams)
        #expect(labels[30] == "Japanese (AAC, Stereo) (Default)")
        #expect(labels[31] == "Japanese (AAC, Stereo)")
        #expect(labels.values.allSatisfy { !$0.contains("#") })

        let rows = MediaStream.trackPresentations(for: streams)
        #expect(rows[30] == .init(title: "Japanese", detail: "AAC · Stereo · Default"))
        #expect(rows[31] == .init(title: "Japanese", detail: "AAC · Stereo"))
    }

    @Test func subtitlePresentationsSurfaceCleanMetadataAndSuppressNoisyCodecs() {
        let streams = [
            MediaStream(id: 40, streamType: 3, key: "/library/streams/40", codec: "srt", language: "English", displayTitle: "English"),
            MediaStream(id: 41, streamType: 3, key: nil, codec: "pgs", language: "English", displayTitle: "English", forced: true),
            MediaStream(id: 42, streamType: 3, key: nil, codec: "mov_text", language: "English", displayTitle: "English", extendedDisplayTitle: "English (MOV_TEXT)", hearingImpaired: true),
        ]

        let rows = MediaStream.trackPresentations(for: streams)
        #expect(rows[40] == .init(title: "English", detail: "SRT · External"))
        #expect(rows[41] == .init(title: "English", detail: "Forced · PGS"))
        #expect(rows[42] == .init(title: "English SDH", detail: nil))
    }
}
