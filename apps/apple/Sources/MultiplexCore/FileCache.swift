import Foundation

/// Files that can be fetched again, in one folder and up to a size. What was not used for the longest time
/// goes first. All of its work happens away from the main thread.
public actor FileCache {
    private let folder: URL
    private let limit: Int
    /// How much is there; `nil` until somebody looked.
    private var size: Int?

    public init(_ folder: URL, limit: Int) {
        self.folder = folder
        self.limit = limit
    }

    public func read(_ name: String) -> Data? {
        let file = folder.appendingPathComponent(name, isDirectory: false)
        guard let data = try? Data(contentsOf: file) else { return nil }
        try? FileManager.default.setAttributes([.modificationDate: Date()], ofItemAtPath: file.path)
        return data
    }

    /// Reads on the caller's own thread, for the few files that the first picture on screen waits for.
    public nonisolated func readNow(_ name: String) -> Data? { try? Data(contentsOf: folder.appendingPathComponent(name, isDirectory: false)) }

    /// Keeps `data`, unless it is too large to share the space with anything else.
    /// - Parameter isWanted: Asked last of all, so that nothing is kept that was wiped in the meantime.
    public func write(_ data: Data, as name: String, isWanted: @Sendable () -> Bool = { true }) {
        guard data.count <= limit / 4, isWanted() else { return }
        let file = folder.appendingPathComponent(name, isDirectory: false)
        let before = (try? file.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0
        do {
            try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
            try data.write(to: file, options: .atomic)
        } catch {
            // A full disk costs the copy, nothing else.
            return
        }
        size = (size ?? files().reduce(0) { $0 + $1.size } - data.count + before) + data.count - before
        if size ?? 0 > limit { makeRoom() }
    }

    public func removeAll() {
        try? FileManager.default.removeItem(at: folder)
        size = nil
    }

    private struct File {
        let url: URL
        let size: Int
        let usedAt: Date
    }

    private func files() -> [File] {
        let keys: Set<URLResourceKey> = [.fileSizeKey, .contentModificationDateKey]
        let urls = (try? FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: Array(keys))) ?? []
        return urls.map { url in
            let values = try? url.resourceValues(forKeys: keys)
            return File(url: url, size: values?.fileSize ?? 0, usedAt: values?.contentModificationDate ?? .distantPast)
        }
    }

    /// Down to four fifths, so that the next file does not have to look again.
    private func makeRoom() {
        let all = files()
        var left = all.reduce(0) { $0 + $1.size }
        for file in all.sorted(by: { $0.usedAt < $1.usedAt }) where left > limit / 5 * 4 {
            guard (try? FileManager.default.removeItem(at: file.url)) != nil else { continue }
            left -= file.size
        }
        size = left
    }
}

/// A file name that stands for `parts` and tells nothing about them. The same on every start.
public enum StableName {
    public static func of(_ parts: [String]) -> String {
        let bytes = parts.joined(separator: "\u{0}").utf8
        return [0xcbf2_9ce4_8422_2325, 0x9e37_79b9_7f4a_7c15].map { (seed: UInt64) in
            var hash = seed
            for byte in bytes {
                hash ^= UInt64(byte)
                hash &*= 0x0000_0100_0000_01b3
            }
            let hex = String(hash, radix: 16)
            return String(repeating: "0", count: 16 - hex.count) + hex
        }.joined()
    }

    /// The address of a picture without its token, and without the size it was asked for in.
    public static func picture(_ url: URL) -> String { of(url, on: "", without: ["X-Plex-Token", "width", "height"]) }

    /// `url` by the server it belongs to and without its token, both of which change while the picture or
    /// page behind it does not.
    static func of(_ url: URL, on server: String, for profile: String = "", without left: Set<String> = ["X-Plex-Token"]) -> String {
        let parts = URLComponents(url: url, resolvingAgainstBaseURL: true)
        let query = (parts?.queryItems ?? []).filter { !left.contains($0.name) }.map { "\($0.name)=\($0.value ?? "")" }
        return of([profile, server, parts?.percentEncodedPath ?? url.path] + query.sorted())
    }
}
