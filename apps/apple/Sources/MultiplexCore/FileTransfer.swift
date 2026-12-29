import Foundation
#if canImport(FoundationNetworking)
import FoundationNetworking
#endif

/// What a server says of a file, to tell the rest of it from the rest of another.
///
/// Plex ignores `If-Range`. After a file was replaced, it answers a request for the rest of the old one with
/// the rest of the new one, and the system joins the two without a word. Only this tells.
public struct FileVersion: Codable, Sendable, Equatable {
    let etag: String?
    let modified: String?
    /// Of the whole file.
    let size: Int64?

    /// Whether `rest` belongs to the same file. An `ETag` that is gone, or another date, means another file.
    /// Next to an `ETag`, an answer may leave the date out.
    func goesOn(with rest: FileVersion) -> Bool {
        let hasSameDate = modified == nil || rest.modified == modified || (rest.modified == nil && etag != nil)
        let hasSameSize = size == nil || rest.size == nil || rest.size == size
        return (etag == nil || rest.etag == etag) && hasSameDate && hasSameSize
    }

    /// The version of the file that `answers` brought, in their order, or `nil` if they brought parts of
    /// several, or if nothing tells. `known` is what an earlier transfer began with.
    public static func of(_ answers: [FileAnswer], after known: FileVersion?) -> FileVersion? {
        var version = known
        for answer in answers {
            if answer.isWhole {
                version = answer.version
            } else if version?.goesOn(with: answer.version) != true {
                return nil
            }
        }
        return version
    }
}

/// An answer that brings a file, or the rest of one.
public struct FileAnswer: Sendable, Equatable {
    /// Whether it starts at the first byte, whatever arrived before.
    public let isWhole: Bool
    public let version: FileVersion

    init(isWhole: Bool, version: FileVersion) {
        self.isWhole = isWhole
        self.version = version
    }

    /// `nil` for an answer without a file, such as an error.
    public init?(_ response: HTTPURLResponse) {
        guard (200..<300).contains(response.statusCode) else { return nil }
        isWhole = response.statusCode != 206
        version = FileVersion(
            etag: response.value(forHTTPHeaderField: "ETag"),
            modified: response.value(forHTTPHeaderField: "Last-Modified"),
            size: FileTransferEnd.promised(
                contentRange: response.value(forHTTPHeaderField: "Content-Range"),
                contentLength: response.expectedContentLength
            )
        )
    }
}

/// How the transfer of a whole file ended.
public enum FileTransferEnd: Sendable, Equatable {
    case whole
    /// The connection broke off, or less arrived than the server promised.
    case cutOff
    /// The server has another file by now, so what had arrived is of no use.
    case replaced
    /// The server answered with an error instead of the file.
    case refused(status: Int)
    /// This device could not write it.
    case unwritable

    /// What an answer came to. `size` is what arrived, `promised` what the server said it would be.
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
        case .cutOff, .replaced: true
        case let .refused(status): status == 408 || status == 416 || status == 429 || status >= 500
        case .whole, .unwritable: false
        }
    }

    /// Why nothing more comes, to follow "was not downloaded:".
    public func reason(server: String, isConverted: Bool) -> String {
        switch self {
        case .cutOff where isConverted:
            "the connection broke off, and a file that \(server) converted cannot go on from the middle. Try again to start over."
        case .cutOff, .whole:
            "the connection to \(server) kept breaking off. Try again to go on from where it stopped."
        case .replaced:
            "the file on \(server) changed while it was on its way. Try again to fetch the new one."
        case .refused(status: 401), .refused(status: 403):
            "\(server) does not let this profile download it. The server's owner can change that."
        case .refused(status: 404), .refused(status: 410):
            isConverted ? "\(server) no longer has the copy it converted. Try again to have it converted again." : "\(server) no longer has this file."
        case let .refused(status):
            "\(server) would not send it (HTTP \(status)). Try again in a moment."
        case .unwritable:
            "this device could not save it. Free up some space, then try again."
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
