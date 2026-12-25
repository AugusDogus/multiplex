import Foundation
import Testing
@testable import MultiplexCore

@Suite struct OfflineConversionTests {
    private func episode(container: String, video: String = "h264", audio: String = "aac") throws -> MediaItem {
        let json = """
        {"ratingKey":"9","key":"/library/metadata/9","type":"episode","title":"Pilot","duration":60000,
         "Media":[{"container":"\(container)","videoCodec":"\(video)","audioCodec":"\(audio)","width":1920,"height":1080,
         "Part":[{"id":1,"key":"/library/parts/1/file.\(container)","container":"\(container)"}]}]}
        """
        return try JSONDecoder().decode(MediaItem.self, from: Data(json.utf8))
    }

    @Test func onlyFilesAppleCannotOpenAreConverted() throws {
        #expect(try !OfflineConversion.isNeeded(for: episode(container: "mp4")))
        #expect(try OfflineConversion.isNeeded(for: episode(container: "mkv")))
        #expect(try OfflineConversion.isNeeded(for: episode(container: "mp4", audio: "dca")))
    }

    @Test func theServerPreparesServesAndForgetsACopy() async throws {
        let host = "10-0-0-2.abc.plex.direct"
        let http = FakeHTTP([
            "\(host)/downloadQueue": FakeHTTP.json(#"{"MediaContainer":{"DownloadQueue":[{"id":2,"status":"done"}]}}"#),
            "\(host)/downloadQueue/2/add": FakeHTTP.json(#"{"MediaContainer":{"AddedQueueItems":[{"key":"/library/metadata/9","id":20}]}}"#),
            "\(host)/downloadQueue/2/items/20": FakeHTTP.json(
                #"{"MediaContainer":{"DownloadQueueItem":[{"id":20,"status":"processing","TranscodeSession":{"progress":40.0}}]}}"#
            ),
        ])
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
        let copy = try await OfflineConversion.start(ctx, Fixtures.server, item: episode(container: "mkv"))
        #expect(copy.fileExtension == "mp4")
        #expect(try await copy.status(ctx, Fixtures.server) == .preparing(progress: 0.4))
        let file = try copy.fileURL(ctx, Fixtures.server)
        #expect(file.path == "/downloadQueue/2/item/20/media")
        #expect(file.query?.contains("X-Plex-Client-Identifier=") == true)
        try await copy.discard(ctx, Fixtures.server)
        let sent = await http.requests.map { "\($0.method.rawValue) \($0.url.path)" }
        #expect(sent == ["POST /downloadQueue", "POST /downloadQueue/2/add", "GET /downloadQueue/2/items/20", "DELETE /downloadQueue/2/items/20"])
    }

    @Test func aDownloadNobodyIsWorkingOnCanBeRetried() {
        let interrupted = DownloadStatus.failed(message: "Download interrupted. Tap retry to resume.")
        #expect(DownloadStatus.downloading(progress: 0.37).stopped == interrupted)
        #expect(DownloadStatus.preparing(progress: 0).stopped == interrupted)
        for status in [DownloadStatus.completed(fileName: "a.mp4", byteCount: 9), .failed(message: "No space left.")] {
            #expect(status.stopped == status)
        }
    }

    @Test func hevcIsRetaggedOnlyInItsSampleEntry() throws {
        func box(_ type: String, _ body: Data) -> Data {
            let size = UInt32(body.count + 8)
            return Data((0..<4).map { UInt8(truncatingIfNeeded: size >> (24 - 8 * $0)) }) + Data(type.utf8) + body
        }
        func movie(_ tag: String) -> Data {
            let stsd = box("stsd", Data([0, 0, 0, 0, 0, 0, 0, 1]) + box(tag, Data(count: 20)))
            let track = box("trak", box("tkhd", Data(count: 12)) + box("mdia", box("minf", box("stbl", stsd))))
            // The same letters inside the media itself are not a tag.
            return box("ftyp", Data("isom".utf8)) + box("mdat", Data("hev1".utf8)) + box("moov", track)
        }
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("\(UUID().uuidString).mp4")
        defer { try? FileManager.default.removeItem(at: url) }
        try movie("hev1").write(to: url)
        #expect(try OfflineConversion.retagHEVC(at: url))
        #expect(try Data(contentsOf: url) == movie("hvc1"))
        #expect(try !OfflineConversion.retagHEVC(at: url))
    }
}
