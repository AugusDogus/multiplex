import Foundation
#if canImport(FoundationNetworking)
import FoundationNetworking
#endif

/// How the transfer of a whole file ended.
public enum FileTransferEnd: Sendable, Equatable {
    case whole
    /// The connection broke off, or less arrived than the server promised.
    case cutOff
    /// The server answered with an error instead of the file.
    case refused(status: Int)
    /// This device could not write it.
    case unwritable

    /// What an answer came to. `size` is what arrived, `promised` what the server or its library said it would be.
    public static func of(status: Int, size: Int64, promised: Int64?) -> FileTransferEnd {
        guard (200..<300).contains(status) else { return .refused(status: status) }
        guard size > 0, size == promised ?? size else { return .cutOff }
        return .whole
    }

    /// What an error of `URLSession` came to.
    public static func of(_ error: any Error) -> FileTransferEnd {
        let error = error as NSError
        let unwritable = switch error.domain {
        case NSPOSIXErrorDomain: error.code == 28
        case NSCocoaErrorDomain: error.code == CocoaError.fileWriteOutOfSpace.rawValue
        case NSURLErrorDomain: (-3005 ... -3000).contains(error.code)
        default: false
        }
        if unwritable { return .unwritable }
        guard let cause = error.userInfo[NSUnderlyingErrorKey] as? any Error else { return .cutOff }
        return of(cause)
    }

    /// The length of the whole file an answer belongs to. The last part of one that was continued has
    /// its own `Content-Length`.
    public static func promised(contentRange: String?, contentLength: Int64) -> Int64? {
        if let contentRange { return contentRange.split(separator: "/").last.flatMap { Int64($0) } }
        return contentLength > 0 ? contentLength : nil
    }

    /// Whether the same request may well succeed a little later.
    public var isPassing: Bool {
        switch self {
        case .cutOff: true
        case let .refused(status): status == 408 || status == 416 || status == 429 || status >= 500
        case .whole, .unwritable: false
        }
    }

    /// Why nothing more comes, to follow "was not downloaded:".
    public func reason(server: String, isConverted: Bool) -> String {
        switch self {
        case .cutOff where isConverted:
            "the connection broke off, and a file that \(server) converted cannot go on from the middle. Retry starts it over."
        case .cutOff, .whole:
            "the connection to \(server) kept breaking off. Retry goes on from where it stopped."
        case .refused(status: 401), .refused(status: 403):
            "\(server) does not let this profile download it. The server's owner can change that."
        case .refused(status: 404), .refused(status: 410):
            isConverted ? "\(server) no longer has the copy it converted. Retry has it converted again." : "\(server) no longer has this file."
        case let .refused(status):
            "\(server) would not send it (HTTP \(status)). Retry in a moment."
        case .unwritable:
            "this device could not save it. Free up some space, then retry."
        }
    }
}

/// How often a download that breaks off is taken up again by itself, and how long it waits before.
public struct DownloadPatience: Sendable, Equatable {
    private static let pauses: [TimeInterval] = [1, 3, 10, 30, 60]
    private var tries = 0
    private var furthest: Int64 = 0

    public init() {}

    /// A download that gets further than ever has not been tried in vain.
    public mutating func reached(_ bytes: Int64) {
        guard bytes > furthest else { return }
        furthest = bytes
        tries = 0
    }

    /// The pause before the next try, or `nil` once it is time to say so instead.
    public mutating func pause() -> TimeInterval? {
        guard tries < Self.pauses.count else { return nil }
        defer { tries += 1 }
        return Self.pauses[tries]
    }
}

extension PlexContext {
    /// Asks a server for a file. The token travels in a header, so no address that is kept or logged holds it.
    public func fileRequest(_ url: URL, token: String) -> URLRequest {
        var request = URLRequest(url: url)
        for (name, value) in identity.headers { request.setValue(value, forHTTPHeaderField: name) }
        request.setValue(token, forHTTPHeaderField: "X-Plex-Token")
        return request
    }
}
