#if os(iOS) || os(tvOS)
import ImageIO
import MultiplexCore
import SwiftUI
import Synchronization
import UIKit

/// Every picture the app shows, in memory at the size it is shown and on disk as it came. Pictures are told
/// apart by server, address and size, without the token.
public final class PictureStore: Sendable {
    public static let shared = PictureStore()

    public enum Outcome: Sendable {
        case picture(UIImage)
        /// The same picture in another size, until the server is back.
        case stand(UIImage)
        /// The server has none, or none that can be drawn.
        case missing
        /// It may be there another time.
        case failed
    }

    private struct Servers {
        /// Machine identifiers by origin: the address of a server changes, its pictures do not.
        var names: [String: String] = [:]
        /// The origin of a server that is known to be away, which is not asked.
        var away: String?
        var onFailure: (@Sendable (URL) -> Void)?
        /// Goes up when everything is forgotten.
        var life = 0
        /// Until when pictures on the device are drawn along with the page they are on.
        var drawsAtOnceUntil: ContinuousClock.Instant?
        /// Those fetched before they are scrolled to, by name.
        var ahead: [String: Task<Outcome, Never>] = [:]
    }

    /// `NSCache` may be used from any thread.
    private struct Memory: @unchecked Sendable {
        let pictures = NSCache<NSString, UIImage>()
    }

    private let memory = Memory()
    private let files: FileCache
    private let servers = Mutex(Servers())
    /// The system's own store would write every address to disk, with its token.
    private let session: URLSession = {
        let configuration = URLSessionConfiguration.ephemeral
        configuration.urlCache = nil
        configuration.timeoutIntervalForRequest = 20
        return URLSession(configuration: configuration)
    }()

    private init() {
        let caches = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask).first ?? FileManager.default.temporaryDirectory
        files = FileCache(caches.appendingPathComponent("Multiplex/Pictures-v1", isDirectory: true), limit: 150_000_000)
        memory.pictures.totalCostLimit = 100_000_000
    }

    /// Whose pictures these are.
    public func use(_ all: [VerifiedServer], onFailure: @escaping @Sendable (URL) -> Void) {
        servers.withLock {
            for server in all { $0.names[Self.origin(server.uri)] = server.machineIdentifier }
            $0.onFailure = onFailure
        }
    }

    public func setAway(_ server: URL?) { servers.withLock { $0.away = server.map(Self.origin) } }

    public func wipe() async {
        servers.withLock {
            $0.names = [:]
            $0.life += 1
        }
        memory.pictures.removeAllObjects()
        await files.removeAll()
    }

    private static func origin(_ url: URL) -> String { "\(url.scheme ?? "")://\(url.host ?? ""):\(url.port ?? 0)" }

    func name(of url: URL, pixels: CGSize) -> String {
        "\(anySize(of: url))-\(Int(pixels.width))x\(Int(pixels.height))"
    }

    /// Names the file that says in which size a picture was last kept.
    private func anySize(of url: URL) -> String {
        let origin = Self.origin(url)
        return StableName.of([servers.withLock { $0.names[origin] } ?? origin, StableName.picture(url)])
    }

    /// The same picture as it was shown elsewhere, for when it cannot be had in the right size.
    private func otherSize(of url: URL, pixels: CGSize) async -> Outcome {
        guard let name = await files.read(anySize(of: url)), let data = await files.read(String(decoding: name, as: UTF8.self)),
              let image = await Self.decode(data, pixels)
        else { return .failed }
        return .stand(image)
    }

    /// What can be drawn at once.
    func held(_ name: String) -> UIImage? { memory.pictures.object(forKey: name as NSString) }

    /// For a start: the first page comes with its pictures, and not before them.
    public func drawAtOnce(for time: Duration) { servers.withLock { $0.drawsAtOnceUntil = ContinuousClock.now + time } }

    public func drawn(_ url: URL, pixels: CGSize) -> UIImage? { drawn(name(of: url, pixels: pixels), pixels: pixels) }

    /// What can be drawn at once, which during a start is also what the device has.
    func drawn(_ name: String, pixels: CGSize) -> UIImage? {
        if let held = held(name) { return held }
        guard servers.withLock({ $0.drawsAtOnceUntil.map { $0 > ContinuousClock.now } ?? false }), let data = files.readNow(name) else { return nil }
        return Self.draw(data, pixels).map { hold($0, name) }
    }

    /// Fetches pictures before they are scrolled to, a few at a time, in the size their addresses say.
    public func fetchAhead(_ urls: [URL]) async {
        await withTaskGroup(of: Void.self) { group in
            var left = urls.filter { url in url.pictureSize.map { held(name(of: url, pixels: $0)) == nil } ?? false }[...]
            var underWay = 0
            while underWay > 0 || !left.isEmpty, !Task.isCancelled {
                if underWay < Self.ahead, let url = left.popFirst() {
                    underWay += 1
                    group.addTask { await self.fetchAhead(url) }
                } else {
                    await group.next()
                    underWay -= 1
                }
            }
        }
    }

    private static let ahead = 3

    private func fetchAhead(_ url: URL) async {
        guard let pixels = url.pictureSize else { return }
        let name = name(of: url, pixels: pixels)
        let task: Task<Outcome, Never>? = servers.withLock { servers in
            guard servers.ahead[name] == nil else { return nil }
            let task = Task(priority: .utility) { await self.load(url, pixels: pixels, name: name) }
            servers.ahead[name] = task
            return task
        }
        guard let task else { return }
        _ = await task.value
        servers.withLock { $0.ahead[name] = nil }
    }

    /// - Parameter pixels: How large it is shown. It is made that large and no larger.
    public func picture(_ url: URL, pixels: CGSize) async -> Outcome {
        let name = name(of: url, pixels: pixels)
        if let held = held(name) { return .picture(held) }
        if let ahead = servers.withLock({ $0.ahead[name] }), case let .picture(image) = await ahead.value { return .picture(image) }
        return await load(url, pixels: pixels, name: name)
    }

    private func load(_ url: URL, pixels: CGSize, name: String) async -> Outcome {
        if let data = await files.read(name), let image = await Self.decode(data, pixels) { return .picture(hold(image, name)) }
        guard !Task.isCancelled else { return .failed }
        let (isAway, life) = servers.withLock { ($0.away == Self.origin(url), $0.life) }
        guard !isAway else { return await otherSize(of: url, pixels: pixels) }
        guard let (data, response) = try? await session.data(from: url) else {
            guard !Task.isCancelled else { return .failed }
            servers.withLock { $0.onFailure }?(url)
            return await otherSize(of: url, pixels: pixels)
        }
        let status = (response as? HTTPURLResponse)?.statusCode ?? 200
        guard status < 500 else {
            servers.withLock { $0.onFailure }?(url)
            return await otherSize(of: url, pixels: pixels)
        }
        guard (200..<300).contains(status), let image = await Self.decode(data, pixels) else { return .missing }
        let isWanted: @Sendable () -> Bool = { self.servers.withLock { $0.life == life } }
        await files.write(data, as: name, isWanted: isWanted)
        await files.write(Data(name.utf8), as: anySize(of: url), isWanted: isWanted)
        return .picture(hold(image, name))
    }

    private func hold(_ image: UIImage, _ name: String) -> UIImage {
        let cost = image.cgImage.map { $0.bytesPerRow * $0.height } ?? 0
        memory.pictures.setObject(image, forKey: name as NSString, cost: cost)
        return image
    }

    /// Draws the picture ahead, away from the main thread, just large enough to fill `pixels`.
    @concurrent
    private static func decode(_ data: Data, _ pixels: CGSize) async -> UIImage? { draw(data, pixels) }

    private static func draw(_ data: Data, _ pixels: CGSize) -> UIImage? {
        guard let source = CGImageSourceCreateWithData(data as CFData, [kCGImageSourceShouldCache: false] as CFDictionary),
              let about = CGImageSourceCopyPropertiesAtIndex(source, 0, nil) as? [CFString: Any],
              let width = about[kCGImagePropertyPixelWidth] as? CGFloat, let height = about[kCGImagePropertyPixelHeight] as? CGFloat,
              width > 0, height > 0
        else { return nil }
        let scale = min(1, max(pixels.width / width, pixels.height / height))
        let options: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceShouldCacheImmediately: true,
            kCGImageSourceThumbnailMaxPixelSize: Int((max(width, height) * scale).rounded(.up)),
        ]
        return CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary).map { UIImage(cgImage: $0) }
    }
}

extension EnvironmentValues {
    /// Goes up when the server is back: pictures that did not come are asked for again.
    @Entry public var pictureRound: Int = 0
}

/// A picture from a server. It comes from the device when it was shown before, and is asked for again when
/// it did not come.
public struct Picture<Shown: View, Placeholder: View>: View {
    private let url: URL?
    private let pixels: CGSize
    private let shownAs: (UIImage) -> Shown
    private let placeholder: () -> Placeholder
    @State private var loaded: Loaded?
    /// Whose picture is known not to come, for now or ever.
    @State private var missing: String?
    @Environment(\.pictureRound) private var round

    private struct Loaded {
        let name: String
        let image: UIImage
        var isStandIn = false
    }

    private struct Request: Equatable {
        /// The token may change under it; the picture does not.
        let name: String?
        let round: Int
    }

    /// One lost request is no missing picture.
    private static var pauses: [Duration] { [.zero, .seconds(1), .seconds(4)] }

    /// - Parameter side: How many pixels it is shown at, for a picture whose address does not say so.
    public init(url: URL?, side: CGFloat = 512, @ViewBuilder content: @escaping (Image) -> Shown, @ViewBuilder placeholder: @escaping () -> Placeholder) {
        self.init(url: url, side: side, drawing: { content(Image(uiImage: $0)) }, placeholder: placeholder)
    }

    /// For a view that looks at the picture before it shows it.
    public init(url: URL?, side: CGFloat = 512, drawing: @escaping (UIImage) -> Shown, @ViewBuilder placeholder: @escaping () -> Placeholder) {
        self.url = url
        pixels = url.flatMap(\.pictureSize) ?? CGSize(width: side, height: side)
        shownAs = drawing
        self.placeholder = placeholder
    }

    public var body: some View {
        let name = url.map { PictureStore.shared.name(of: $0, pixels: pixels) }
        ZStack {
            if let name, let image = loaded?.name == name ? loaded?.image : PictureStore.shared.drawn(name, pixels: pixels) {
                shownAs(image)
            } else if name == nil || missing == name {
                // Not while it is only on its way: that would be one picture turning into another.
                placeholder()
            }
        }
        .task(id: Request(name: name, round: round)) { await load(name) }
    }

    private func load(_ name: String?) async {
        guard let url, let name else { return loaded = nil }
        if let loaded, loaded.name == name, !loaded.isStandIn { return }
        for pause in Self.pauses {
            do { try await Task.sleep(for: pause) } catch { return }
            switch await PictureStore.shared.picture(url, pixels: pixels) {
            case let .picture(image):
                if !Task.isCancelled { loaded = Loaded(name: name, image: image) }
                return
            case let .stand(image):
                if !Task.isCancelled { loaded = Loaded(name: name, image: image, isStandIn: true) }
            case .missing: return missing = name
            case .failed:
                if Task.isCancelled { return }
                missing = name
            }
        }
    }
}

extension URL {
    /// The size a server was asked to make a picture in.
    public var pictureSize: CGSize? {
        let items = URLComponents(url: self, resolvingAgainstBaseURL: false)?.queryItems
        func number(_ name: String) -> CGFloat? { items?.first { $0.name == name }?.value.flatMap(Double.init).map { CGFloat($0) } }
        guard let width = number("width"), let height = number("height") else { return nil }
        return CGSize(width: width, height: height)
    }
}
#endif
