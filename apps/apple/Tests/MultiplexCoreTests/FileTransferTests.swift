import Foundation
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
