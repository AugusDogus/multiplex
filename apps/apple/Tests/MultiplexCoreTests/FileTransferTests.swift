import Foundation
#if canImport(FoundationNetworking)
import FoundationNetworking
#endif
import Testing
@testable import MultiplexCore

@Suite struct FileTransferTests {
    @Test func aShortFileIsNeverWhole() {
        #expect(FileTransferEnd.of(status: 200, size: 400, promised: 400) == .whole)
        #expect(FileTransferEnd.of(status: 200, size: 399, promised: 400) == .cutOff)
        #expect(FileTransferEnd.of(status: 200, size: 0, promised: nil) == .cutOff)
        // A server that says no length is believed.
        #expect(FileTransferEnd.of(status: 200, size: 399, promised: nil) == .whole)
        #expect(FileTransferEnd.of(status: 404, size: 90, promised: 90) == .refused(status: 404))
    }

    @Test func aContinuedFileIsMeasuredAsAWhole() {
        #expect(FileTransferEnd.promised(contentRange: "bytes 300-399/400", contentLength: 100) == 400)
        #expect(FileTransferEnd.promised(contentRange: "bytes 300-399/*", contentLength: 100) == nil)
        #expect(FileTransferEnd.promised(contentRange: nil, contentLength: 400) == 400)
        #expect(FileTransferEnd.promised(contentRange: nil, contentLength: -1) == nil)
    }

    private func version(_ etag: String? = "\"1\"", _ modified: String? = "Mon", _ size: Int64? = 400) -> FileVersion {
        FileVersion(etag: etag, modified: modified, size: size)
    }

    @Test func theRestOfAnotherFileIsNeverJoined() {
        let first = version()
        #expect(first.goesOn(with: version()))
        #expect(first.goesOn(with: version("\"1\"", nil)))
        let others = [version("\"2\""), version(nil), version("\"1\"", "Tue"), version("\"1\"", "Mon", 500)]
        for other in others { #expect(!first.goesOn(with: other)) }
        // With nothing but a date, the date has to be there. With neither, the size decides.
        #expect(!version(nil).goesOn(with: version(nil, nil)))
        #expect(version(nil, nil).goesOn(with: version(nil, nil)))
        #expect(!version(nil, nil).goesOn(with: version(nil, nil, 500)))
    }

    @Test func aFileIsJudgedByAllItsAnswers() {
        func whole(_ version: FileVersion) -> FileAnswer { FileAnswer(isWhole: true, version: version) }
        func rest(_ version: FileVersion) -> FileAnswer { FileAnswer(isWhole: false, version: version) }
        let (old, new) = (version(), version("\"2\""))
        #expect(FileVersion.of([whole(old), rest(old), rest(old)], after: nil) == old)
        #expect(FileVersion.of([whole(old), rest(new)], after: nil) == nil)
        #expect(FileVersion.of([whole(old), rest(new), rest(old)], after: nil) == nil)
        // Sent from its start again, it is simply the new one.
        #expect(FileVersion.of([whole(old), whole(new), rest(new)], after: nil) == new)
        // Continued by another transfer.
        #expect(FileVersion.of([rest(old)], after: old) == old)
        #expect(FileVersion.of([rest(new)], after: old) == nil)
        // Nothing says what the first part was of.
        #expect(FileVersion.of([rest(old)], after: nil) == nil)
    }

    @Test func anAnswerSaysWhichFileItBrings() throws {
        let url = try #require(URL(string: "http://den/library/parts/1/file.mkv"))
        func answer(_ status: Int, _ headers: [String: String]) throws -> FileAnswer? {
            FileAnswer(try #require(HTTPURLResponse(url: url, statusCode: status, httpVersion: "HTTP/1.1", headerFields: headers)))
        }
        let rest = try answer(206, ["ETag": "\"1\"", "Last-Modified": "Mon", "Content-Range": "bytes 300-399/400", "Content-Length": "100"])
        #expect(rest == FileAnswer(isWhole: false, version: version()))
        #expect(try answer(200, ["Content-Length": "400"]) == FileAnswer(isWhole: true, version: version(nil, nil)))
        #expect(try answer(503, [:]) == nil)
    }

    @Test func aFullDiskIsNotTakenForALostConnection() {
        let full = NSError(domain: NSPOSIXErrorDomain, code: 28)
        #expect(FileTransferEnd.of(full) == .unwritable)
        #expect(FileTransferEnd.of(NSError(domain: NSURLErrorDomain, code: -3003)) == .unwritable)
        #expect(FileTransferEnd.of(NSError(domain: NSURLErrorDomain, code: -1, userInfo: [NSUnderlyingErrorKey: full])) == .unwritable)
        #expect(FileTransferEnd.of(NSError(domain: NSURLErrorDomain, code: -1005)) == .cutOff)
        #expect(!FileTransferEnd.unwritable.isPassing)
    }

    @Test func onlyWhatMayPassIsTriedAgain() {
        for status in [408, 416, 429, 500, 503] { #expect(FileTransferEnd.refused(status: status).isPassing) }
        for status in [401, 403, 404, 410] { #expect(!FileTransferEnd.refused(status: status).isPassing) }
    }

    @Test func patienceEndsUnlessTheDownloadGetsFurther() {
        var patience = DownloadPatience()
        func pauses() -> [TimeInterval] {
            var found: [TimeInterval] = []
            while let pause = patience.pause() { found.append(pause) }
            return found
        }
        patience.reached(100)
        #expect(pauses() == [1, 3, 10, 30, 60])
        // The same place again, as with a file that starts over each time.
        patience.reached(100)
        #expect(pauses().isEmpty)
        patience.reached(101)
        #expect(pauses().count == 5)
    }

    @Test func aDownloadSaysWhatItWaitsFor() {
        #expect(DownloadStatus.queued(progress: 0).summary(waitingFor: nil) == "Waiting to download")
        #expect(DownloadStatus.queued(progress: 0.429).summary(waitingFor: .network) == "Waiting for a network, 42%")
        #expect(DownloadStatus.downloading(progress: 0.429).summary(waitingFor: .server) == "Waiting for your Plex server, 42%")
        #expect(DownloadStatus.downloading(progress: 0.429).summary(waitingFor: nil) == "Downloading, 42%")
        #expect(DownloadStatus.preparing(progress: 0).summary(waitingFor: nil) == "Preparing, 0%")
        // Never whole before it is.
        #expect(DownloadStatus.downloading(progress: 0.999).summary(waitingFor: nil) == "Downloading, 99%")
    }
}
