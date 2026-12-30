import Foundation
import Testing
@testable import MultiplexCore

/// A folder of its own for each test, gone with it.
final class Folder {
    let url = FileManager.default.temporaryDirectory.appendingPathComponent("mpx-\(UUID().uuidString)", isDirectory: true)
    deinit { try? FileManager.default.removeItem(at: url) }

    /// Every file, by name, with what is in it.
    var files: [String: String] {
        let all = FileManager.default.enumerator(at: url, includingPropertiesForKeys: nil)?.compactMap { $0 as? URL } ?? []
        return all.filter { !$0.hasDirectoryPath }.reduce(into: [:]) { $0[$1.lastPathComponent] = (try? String(contentsOf: $1, encoding: .utf8)) ?? "" }
    }
}

@Suite("Files that can be fetched again")
struct FileCacheTests {
    @Test func whatWasNotUsedForTheLongestTimeGoesFirst() async throws {
        let folder = Folder()
        let cache = FileCache(folder.url, limit: 100)
        let piece = Data(repeating: 1, count: 24)
        for name in ["a", "b", "c", "d"] {
            await cache.write(piece, as: name)
            try await Task.sleep(for: .milliseconds(20))
        }
        #expect(await cache.read("a") == piece)
        try await Task.sleep(for: .milliseconds(20))
        await cache.write(piece, as: "e")
        #expect(folder.files.keys.sorted() == ["a", "d", "e"])
        // One that would push out everything else is not worth it.
        await cache.write(Data(repeating: 1, count: 26), as: "large")
        #expect(await cache.read("large") == nil)
    }

    @Test func writingOneAgainTakesNoMoreRoom() async {
        let folder = Folder()
        let cache = FileCache(folder.url, limit: 100)
        await cache.write(Data(repeating: 1, count: 20), as: "other")
        for _ in 0..<20 { await cache.write(Data(repeating: 1, count: 20), as: "same") }
        #expect(folder.files.count == 2)
        await cache.removeAll()
        #expect(await cache.read("same") == nil)
        await cache.write(Data(), as: "late") { false }
        #expect(folder.files.isEmpty)
    }

    @Test func aNameIsTheSameWhateverTheTokenAndAddress() throws {
        let url = { (text: String) in try #require(URL(string: text)) }
        let first = StableName.of(try url("https://a.plex.direct/photo?url=%2Fx&width=10&X-Plex-Token=one"), on: "haus")
        #expect(first == StableName.of(try url("https://b.plex.direct:32400/photo?X-Plex-Token=two&width=10&url=%2Fx"), on: "haus"))
        #expect(first != StableName.of(try url("https://a.plex.direct/photo?url=%2Fx&width=10"), on: "cabin"))
        #expect(first != StableName.of(try url("https://a.plex.direct/photo?url=%2Fy&width=10"), on: "haus"))
        // A picture is found again in another size.
        #expect(StableName.picture(try url("https://a/p?url=%2Fx&width=10&height=9")) == StableName.picture(try url("https://a/p?url=%2Fx&width=20&height=18")))
        #expect(first.count == 32 && first.allSatisfy(\.isHexDigit))
    }
}
