import Foundation
#if canImport(FoundationNetworking)
import FoundationNetworking
#endif

public enum HTTPMethod: String, Sendable {
    case get = "GET"
    case post = "POST"
    case put = "PUT"
    case delete = "DELETE"
}

public struct HTTPRequest: Sendable, Equatable {
    public var method: HTTPMethod
    public var url: URL
    public var headers: [String: String]
    public var body: Data?
    public var timeout: Duration

    public init(
        method: HTTPMethod = .get,
        url: URL,
        headers: [String: String] = [:],
        body: Data? = nil,
        timeout: Duration = .seconds(15)
    ) {
        self.method = method
        self.url = url
        self.headers = headers
        self.body = body
        self.timeout = timeout
    }
}

public struct HTTPResponse: Sendable, Equatable {
    public let status: Int
    public let body: Data

    public init(status: Int, body: Data) {
        self.status = status
        self.body = body
    }
}

/// Injectable HTTP boundary so the core stays deterministic under test.
public protocol HTTPTransport: Sendable {
    func send(_ request: HTTPRequest, operation: String) async throws(PlexError) -> HTTPResponse
}

/// Refuses every redirect: a token could be forwarded off the verified origin, and an
/// unauthenticated `/identity` probe could be redirected to spoof another server's identity.
/// The 3xx surfaces as an `httpStatus` error instead.
final class AuthenticatedRedirectPolicy: NSObject, URLSessionTaskDelegate, Sendable {
    func urlSession(
        _ session: URLSession,
        task: URLSessionTask,
        willPerformHTTPRedirection response: HTTPURLResponse,
        newRequest request: URLRequest,
        completionHandler: @escaping @Sendable (URLRequest?) -> Void
    ) {
        completionHandler(nil)
    }
}

public struct URLSessionHTTPTransport: HTTPTransport {
    private let session: URLSession

    /// Shared session whose delegate enforces `AuthenticatedRedirectPolicy`.
    public static let guarded: URLSession = {
        let configuration = URLSessionConfiguration.default
        // The system's own store would write every request to disk, with its token.
        configuration.urlCache = nil
        return URLSession(configuration: configuration, delegate: AuthenticatedRedirectPolicy(), delegateQueue: nil)
    }()

    public init(session: URLSession = URLSessionHTTPTransport.guarded) {
        self.session = session
    }

    public func send(_ request: HTTPRequest, operation: String) async throws(PlexError) -> HTTPResponse {
        let seconds = Double(request.timeout.components.seconds)
            + Double(request.timeout.components.attoseconds) / 1e18
        var urlRequest = URLRequest(url: request.url, timeoutInterval: seconds)
        urlRequest.httpMethod = request.method.rawValue
        urlRequest.httpBody = request.body
        for (name, value) in request.headers {
            urlRequest.setValue(value, forHTTPHeaderField: name)
        }
        let data: Data
        let response: URLResponse
        do {
            (data, response) = try await session.data(for: urlRequest)
        } catch is CancellationError {
            throw .cancelled(operation: operation)
        } catch let error as URLError where error.code == .cancelled {
            // What URLSession throws when the task is cancelled with the request in flight.
            throw .cancelled(operation: operation)
        } catch {
            throw .transport(operation: operation, url: request.url.absoluteString, reason: error.localizedDescription)
        }
        guard let http = response as? HTTPURLResponse else {
            throw .transport(operation: operation, url: request.url.absoluteString, reason: "response was not HTTP")
        }
        return HTTPResponse(status: http.statusCode, body: data)
    }
}

public enum WebSocketMessage: Sendable, Equatable {
    case text(String)
    case data(Data)
}

/// One open WebSocket. Implementations must be safe to call from any isolation domain.
public protocol WebSocketConnection: Sendable {
    func send(text: String) async throws(PlexError)
    func receive() async throws(PlexError) -> WebSocketMessage
    func close() async
}

public protocol WebSocketTransport: Sendable {
    func connect(url: URL, headers: [String: String]) async throws(PlexError) -> any WebSocketConnection
}

public struct URLSessionWebSocketTransport: WebSocketTransport {
    private let session: URLSession

    public init(session: URLSession = URLSessionHTTPTransport.guarded) {
        self.session = session
    }

    public func connect(url: URL, headers: [String: String]) async throws(PlexError) -> any WebSocketConnection {
        var request = URLRequest(url: url)
        for (name, value) in headers {
            request.setValue(value, forHTTPHeaderField: name)
        }
        let task = session.webSocketTask(with: request)
        task.resume()
        return URLSessionWebSocketConnection(task: task, url: url)
    }
}

/// `URLSessionWebSocketTask` is documented thread-safe; the wrapper holds only immutable state.
final class URLSessionWebSocketConnection: WebSocketConnection, @unchecked Sendable {
    private let task: URLSessionWebSocketTask
    private let url: URL

    init(task: URLSessionWebSocketTask, url: URL) {
        self.task = task
        self.url = url
    }

    func send(text: String) async throws(PlexError) {
        do {
            try await task.send(.string(text))
        } catch {
            throw .transport(operation: "Send SyncPlay frame", url: url.absoluteString, reason: error.localizedDescription)
        }
    }

    func receive() async throws(PlexError) -> WebSocketMessage {
        let message: URLSessionWebSocketTask.Message
        do {
            message = try await task.receive()
        } catch {
            throw .transport(operation: "Receive SyncPlay frame", url: url.absoluteString, reason: error.localizedDescription)
        }
        switch message {
        case let .string(text): return .text(text)
        case let .data(data): return .data(data)
        @unknown default:
            throw .syncPlay(.undecodableFrame(reason: "unknown WebSocket message type"))
        }
    }

    func close() async {
        task.cancel(with: .normalClosure, reason: nil)
    }
}
