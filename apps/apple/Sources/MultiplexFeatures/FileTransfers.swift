#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore

/// Files the system fetches for the app, also while the app is suspended or gone. The system goes on
/// by itself from the same byte (`Range` and `If-Range`) when a server cuts one off or is away.
@MainActor
final class FileTransfers: NSObject {
    enum Event: Sendable {
        case moved(received: Int64, expected: Int64)
        /// An answer is complete. `file` is the receiver's to move or delete.
        case arrived(status: Int, file: URL, promised: Int64?)
        /// It broke off. `place` lets another transfer go on from there.
        case ended(FileTransferEnd, place: Data?)
    }

    /// A transfer the system still knows from an earlier start of the app.
    struct Running {
        let number: Int
        let progress: Double
    }

    /// Told of every event, with the name a transfer was given and its number in the system.
    var onEvent: ((_ name: String, _ number: Int, Event) -> Void)?
    /// What the system wants called once the app it woke has heard everything.
    static var onHeardAll: (() -> Void)?

    private let directory: URL
    private var session: URLSession?

    init(directory: URL) {
        self.directory = directory
    }

    /// Takes the transfers over from the system, whose events come from now on.
    func open() async -> [String: Running] {
        let configuration = URLSessionConfiguration.background(withIdentifier: "gg.multiplex.downloads")
        configuration.sessionSendsLaunchEvents = true
        configuration.isDiscretionary = false
        let session = URLSession(configuration: configuration, delegate: self, delegateQueue: .main)
        self.session = session
        var running: [String: Running] = [:]
        for task in await session.allTasks {
            guard let name = task.taskDescription else { continue }
            let expected = task.countOfBytesExpectedToReceive
            running[name] = Running(
                number: task.taskIdentifier,
                progress: expected > 0 ? min(1, Double(task.countOfBytesReceived) / Double(expected)) : 0
            )
        }
        return running
    }

    func fetch(_ request: URLRequest, as name: String, after pause: TimeInterval) -> Int? {
        start(session?.downloadTask(with: request), as: name, after: pause)
    }

    func resume(_ place: Data, as name: String, after pause: TimeInterval) -> Int? {
        start(session?.downloadTask(withResumeData: place), as: name, after: pause)
    }

    private func start(_ task: URLSessionDownloadTask?, as name: String, after pause: TimeInterval) -> Int? {
        guard let task else { return nil }
        task.taskDescription = name
        if pause > 0 { task.earliestBeginDate = Date(timeIntervalSinceNow: pause) }
        task.resume()
        return task.taskIdentifier
    }

    /// Ends a transfer and hands over its place, if it has one.
    func stop(_ number: Int) async -> Data? {
        guard let task = await session?.allTasks.first(where: { $0.taskIdentifier == number }) as? URLSessionDownloadTask else { return nil }
        return await task.cancelByProducingResumeData()
    }

    func cancel(_ number: Int) {
        Task { [session] in
            await session?.allTasks.first { $0.taskIdentifier == number }?.cancel()
        }
    }
}

extension FileTransfers: URLSessionDownloadDelegate {
    nonisolated func urlSession(
        _ session: URLSession,
        downloadTask: URLSessionDownloadTask,
        didWriteData bytesWritten: Int64,
        totalBytesWritten: Int64,
        totalBytesExpectedToWrite: Int64
    ) {
        tell(downloadTask, .moved(received: totalBytesWritten, expected: totalBytesExpectedToWrite))
    }

    nonisolated func urlSession(_ session: URLSession, downloadTask: URLSessionDownloadTask, didFinishDownloadingTo location: URL) {
        let response = downloadTask.response as? HTTPURLResponse
        let promised = FileTransferEnd.promised(
            contentRange: response?.value(forHTTPHeaderField: "Content-Range"),
            contentLength: response?.expectedContentLength ?? 0
        )
        // The system deletes its file as soon as this returns.
        let kept = directory.appendingPathComponent("\(UUID().uuidString).part", isDirectory: false)
        do {
            try FileManager.default.moveItem(at: location, to: kept)
        } catch {
            return tell(downloadTask, .ended(.of(error), place: nil))
        }
        tell(downloadTask, .arrived(status: response?.statusCode ?? 0, file: kept, promised: promised))
    }

    nonisolated func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: (any Error)?) {
        guard let error else { return }
        let place = (error as NSError).userInfo[NSURLSessionDownloadTaskResumeData] as? Data
        tell(task, .ended(.of(error), place: place))
    }

    nonisolated func urlSessionDidFinishEvents(forBackgroundURLSession session: URLSession) {
        MainActor.assumeIsolated {
            Self.onHeardAll?()
            Self.onHeardAll = nil
        }
    }

    /// The session's delegate queue is the main queue.
    private nonisolated func tell(_ task: URLSessionTask, _ event: Event) {
        guard let name = task.taskDescription else { return }
        let number = task.taskIdentifier
        MainActor.assumeIsolated { onEvent?(name, number, event) }
    }
}
#endif
