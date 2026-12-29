#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore

/// Files the system fetches for the app, also while the app is suspended or gone. The system goes on
/// by itself from the same byte (`Range` and `If-Range`) when a server cuts one off or is away. It does not
/// look whether the rest is of the same file, so every event says what the server answered.
@MainActor
final class FileTransfers: NSObject {
    enum Event: Sendable {
        case moved(received: Int64, expected: Int64)
        /// The server began to send. Not told of an answer that came while the app was away.
        case answered(FileAnswer)
        /// An answer is complete. `file` is the receiver's to move or delete.
        case arrived(status: Int, file: URL, promised: Int64?, answers: [FileAnswer])
        /// It broke off. `place` lets another transfer go on from there.
        case ended(FileTransferEnd, place: Data?, answers: [FileAnswer])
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

    /// A finished file, until the system has told what the server answered on the way.
    private struct Arrival {
        let status: Int
        let file: URL
        let promised: Int64?
    }

    private let directory: URL
    private var session: URLSession?
    private var lastAnswers: [Int: FileAnswer] = [:]
    private var arrivals: [Int: Arrival] = [:]
    /// Every answer of a transfer, also of those the app was not there for.
    private var answers: [Int: [FileAnswer]] = [:]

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
        let number = downloadTask.taskIdentifier
        let answer = (downloadTask.response as? HTTPURLResponse).flatMap(FileAnswer.init)
        let isNew = MainActor.assumeIsolated {
            guard let answer, lastAnswers[number] != answer else { return false }
            lastAnswers[number] = answer
            return true
        }
        if isNew, let answer { tell(downloadTask, .answered(answer)) }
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
            return tell(downloadTask, .ended(.of(error), place: nil, answers: []))
        }
        let arrival = Arrival(status: response?.statusCode ?? 0, file: kept, promised: promised)
        let number = downloadTask.taskIdentifier
        MainActor.assumeIsolated { arrivals[number] = arrival }
    }

    nonisolated func urlSession(_ session: URLSession, task: URLSessionTask, didFinishCollecting metrics: URLSessionTaskMetrics) {
        let number = task.taskIdentifier
        let all = metrics.transactionMetrics.compactMap { ($0.response as? HTTPURLResponse).flatMap(FileAnswer.init) }
        MainActor.assumeIsolated { answers[number] = all }
    }

    nonisolated func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: (any Error)?) {
        let number = task.taskIdentifier
        let last = (task.response as? HTTPURLResponse).flatMap(FileAnswer.init)
        let (arrival, answers) = MainActor.assumeIsolated {
            lastAnswers[number] = nil
            let answers = self.answers.removeValue(forKey: number) ?? []
            return (arrivals.removeValue(forKey: number), answers.isEmpty ? last.map { [$0] } ?? [] : answers)
        }
        if let error {
            let place = (error as NSError).userInfo[NSURLSessionDownloadTaskResumeData] as? Data
            tell(task, .ended(.of(error), place: place, answers: answers))
        } else if let arrival {
            tell(task, .arrived(status: arrival.status, file: arrival.file, promised: arrival.promised, answers: answers))
        }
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
