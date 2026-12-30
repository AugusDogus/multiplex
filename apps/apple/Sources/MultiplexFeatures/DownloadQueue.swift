#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import SwiftUI

/// Fetches the downloads one after the other, oldest first. The system carries each transfer, so it goes
/// on without the app; what is still waiting when the viewer leaves is handed over as well.
extension DownloadsManager {
    /// How long a transfer may stand still before it counts as waiting for its server.
    private static let patienceWithSilence = Duration.seconds(8)
    private static let pauseBetweenAsking = Duration.seconds(20)

    // MARK: What the viewer does

    public func startDownload(_ item: MediaItem, server: VerifiedServer) {
        guard let profile = activeProfileUUID else {
            Self.log.error("Refused download for \(item.ratingKey, privacy: .public): no active Plex profile UUID.")
            return
        }
        let key = DownloadKey(profileUUID: profile, serverMachineIdentifier: server.machineIdentifier, ratingKey: item.ratingKey)
        let hasFile = item.firstPart != nil
        upsert(Entry(
            key: key,
            serverName: server.name,
            item: item,
            status: hasFile ? .queued(progress: 0) : .failed(message: "\"\(item.title)\" has no file to download. Pick a movie, an episode or a song.")
        ))
        saveManifest()
        guard hasFile else { return }
        #if os(iOS)
        notices.ask()
        #endif
        pump()
    }

    /// Takes a failed download up again, from where it stopped if that is still known.
    public func retryDownload(key: DownloadKey) {
        let id = key.storageID
        patience[id] = nil
        update(id) {
            guard $0.status.isFailed else { return }
            $0.status = .queued(progress: 0)
            // The server was told to drop the last one.
            $0.copy = nil
        }
        renew(id)
        #if os(iOS)
        notices.forget(id)
        #endif
        saveManifest()
        pump()
    }

    /// Ends a download, or removes a finished one.
    public func deleteDownload(key: DownloadKey) {
        guard let entry = allEntries.first(where: { $0.key == key }) else { return }
        halt(entry.id)
        DownloadPlace.clear(entry.id)
        if case let .completed(fileName, _) = entry.status {
            Self.removeFileIfPresent(downloadsDirectory.appendingPathComponent(fileName, isDirectory: false))
        }
        if let copy = entry.copy, let server = server(of: entry) { discard(copy, on: server) }
        allEntries.removeAll { $0.key == key }
        #if os(iOS)
        notices.forget(entry.id)
        #endif
        saveManifest()
        pump()
    }

    /// Ends everything under way, for a viewer who signs out. Their downloads start over once they are back.
    func stopForSignOut() {
        for entry in allEntries {
            halt(entry.id)
            // A place holds the token of the account that is leaving.
            DownloadPlace.clear(entry.id)
            if let copy = entry.copy, let server = server(of: entry) { discard(copy, on: server) }
            update(entry.id) {
                $0.copy = nil
                if $0.status.progress != nil { $0.status = .queued(progress: 0) }
            }
        }
        servers = []
        saveManifest()
    }

    /// The rest of the queue goes to the system as the viewer leaves, because a suspended app cannot
    /// start the next download, and the system puts off what an app starts in the background.
    func follow(_ phase: ScenePhase) {
        isLeaving = phase != .active
        if phase == .active {
            noticeRemovedFiles()
            // Nothing was heard while the app was suspended, which says nothing about the server.
            for id in running.keys {
                running[id]?.movedAt = .now
                unanswered.remove(id)
            }
        }
        pump()
        #if os(iOS)
        switch phase {
        case .active: notices.back()
        case .background: notices.leave(entries)
        default: break
        }
        #endif
    }

    /// What a download that is not moving waits for.
    func wait(of entry: Entry, isOffline: Bool) -> DownloadWait? {
        guard entry.status.progress != nil else { return nil }
        if isOffline { return .network }
        if unanswered.contains(entry.id) || server(of: entry) == nil { return .server }
        if case .queued = entry.status { return .turn }
        return nil
    }

    // MARK: The queue

    func openQueue() {
        transfers.onEvent = { [weak self] name, number, event in self?.handle(event, of: name, number) }
        #if os(iOS)
        notices.listen()
        notices.onCancel = { [weak self] in
            guard let self else { return }
            for entry in self.entries where entry.status.progress != nil { self.deleteDownload(key: entry.key) }
        }
        #endif
        Task {
            let known = await transfers.open()
            for (name, transfer) in known where !endedEarly.contains(transfer.number) {
                guard allEntries.contains(where: { $0.id == name && $0.status.progress != nil }) else {
                    transfers.cancel(transfer.number)
                    continue
                }
                running[name] = (transfer.number, .now)
                // The system counts from nothing until the server answers.
                update(name) { $0.status = .downloading(progress: max(transfer.progress, $0.status.progress ?? 0)) }
            }
            for entry in allEntries where running[entry.id] == nil {
                guard case let .downloading(progress) = entry.status else { continue }
                update(entry.id) { $0.status = .queued(progress: progress) }
            }
            isOpen = true
            pump()
        }
        Task { [weak self] in
            while let self {
                self.noticeSilence()
                do { try await Task.sleep(for: .seconds(2)) } catch { return }
            }
        }
    }

    /// Starts whatever can go on now.
    func pump() {
        guard isOpen else { return }
        for entry in entries.sorted(by: { $0.addedAt < $1.addedAt }) {
            guard let server = server(of: entry) else { continue }
            switch entry.status {
            case .completed, .failed, .removed:
                if let copy = entry.copy { drop(copy, of: entry.id, on: server) }
            case .preparing:
                prepare(entry, on: server)
            case .queued where renewing.contains(entry.id): break
            // Only its name was left, so the server has to say again what its file is.
            case .queued where entry.item.firstPart == nil: renew(entry.id)
            case .queued where entry.copy == nil && OfflineConversion.isNeeded(for: entry.item):
                update(entry.id) { $0.status = .preparing(progress: 0) }
                prepare(entry, on: server)
            case .queued:
                if running.isEmpty || isLeaving { fetch(entry.id, from: server) }
            case .downloading: break
            }
        }
    }

    private func server(of entry: Entry) -> VerifiedServer? {
        servers.first { $0.machineIdentifier == entry.key.serverMachineIdentifier }
    }

    private func fetch(_ id: String, from server: VerifiedServer, after pause: TimeInterval = 0) {
        guard running[id] == nil, let entry = allEntries.first(where: { $0.id == id }) else { return }
        do throws(PlexError) {
            let place = DownloadPlace.load(id)
            let number: Int?
            if let place, place.fits(server), let data = place.data, entry.version != nil {
                number = transfers.resume(data, as: id, after: pause)
            } else {
                let url: URL
                if let copy = entry.copy {
                    url = try copy.fileURL(server)
                } else if let part = entry.item.firstPart?.part {
                    url = try PlexURL.server(server.uri, key: part.key, operation: "Download \(entry.item.title)")
                } else { return }
                number = transfers.fetch(context.fileRequest(url, token: server.accessToken), as: id, after: pause)
                update(id) { $0.version = nil }
            }
            guard let number else { return }
            // Whatever becomes of this transfer, the system tells its place anew.
            DownloadPlace(on: server).save(id)
            running[id] = (number, .now.advanced(by: .seconds(pause)))
            update(id) { $0.status = .downloading(progress: $0.status.progress ?? 0) }
            saveManifest()
        } catch {
            fail(id, error.userFacingMessage)
        }
    }

    private func handle(_ event: FileTransfers.Event, of id: String, _ number: Int) {
        if !isOpen {
            switch event {
            case .arrived, .ended: endedEarly.insert(number)
            case .moved, .answered: return
            }
        }
        guard let entry = allEntries.first(where: { $0.id == id }), entry.status.progress != nil, running[id]?.number == number || !isOpen else {
            if case let .arrived(_, file, _, _) = event { Self.removeFileIfPresent(file) }
            return
        }
        switch event {
        case let .moved(received, expected):
            running[id] = (number, .now)
            if unanswered.contains(id) { unanswered.remove(id) }
            patience[id, default: DownloadPatience()].reached(received)
            let progress = expected > 0 ? min(1, Double(received) / Double(expected)) : 0
            // A hundred steps are enough for a bar, and every one draws the page again.
            if case let .downloading(shown) = entry.status, Int(shown * 100) == Int(progress * 100) { return }
            update(id) { $0.status = .downloading(progress: progress) }
            // The page says how much is here after a restart too, also while it waits.
            if Int(progress * 20) != Int((entry.status.progress ?? 0) * 20) { saveManifest() }
        case let .answered(answer):
            // The first answer may have come while the app was away. Then the end tells.
            guard answer.isWhole || entry.version != nil else { return }
            guard let version = FileVersion.of([answer], after: entry.version) else {
                running[id] = nil
                transfers.cancel(number)
                again(entry, .replaced)
                return pump()
            }
            update(id) { $0.version = version }
            saveManifest()
        case let .arrived(status, file, promised, answers):
            running[id] = nil
            if (200..<300).contains(status), FileVersion.of(answers, after: entry.version) == nil {
                Self.removeFileIfPresent(file)
                again(entry, .replaced)
            } else {
                settle(entry, file: file, status: status, promised: promised)
            }
            pump()
        case let .ended(end, place, answers):
            running[id] = nil
            let version = FileVersion.of(answers, after: entry.version)
            update(id) { $0.version = version }
            if var kept = DownloadPlace.load(id) {
                kept.data = version == nil ? nil : place
                kept.save(id)
            }
            again(entry, end)
            pump()
        }
    }

    /// Keeps a file that is whole, and only that.
    private func settle(_ entry: Entry, file: URL, status: Int, promised: Int64?) {
        let id = entry.id
        do {
            let size = try FileManager.default.attributesOfItem(atPath: file.path)[.size] as? NSNumber
            let end = FileTransferEnd.of(status: status, size: size?.int64Value ?? 0, promised: promised)
            guard end == .whole else {
                Self.removeFileIfPresent(file)
                return again(entry, end)
            }
            // A server that gives no length is held to its library, unless the file has come twice like this.
            if promised == nil, entry.copy == nil, !startedOver.contains(id),
               let listed = entry.item.firstPart?.part.size, Int64(listed.whole) != size?.int64Value {
                Self.removeFileIfPresent(file)
                return again(entry, .replaced)
            }
            let ext = entry.copy?.fileExtension
                ?? Self.sanitizedExtension(entry.item.firstPart.map { $0.part.container ?? $0.media.container } ?? nil)
            if entry.copy != nil, ext == "mp4" { try OfflineConversion.retagHEVC(at: file) }
            let name = "\(entry.key.fileStem).\(ext)"
            let target = downloadsDirectory.appendingPathComponent(name, isDirectory: false)
            Self.removeFileIfPresent(target)
            try FileManager.default.moveItem(at: file, to: target)
            finish(id, .completed(fileName: name, byteCount: size?.int64Value ?? 0))
        } catch {
            Self.log.error("Could not keep \(id, privacy: .public): \(error.localizedDescription, privacy: .public)")
            Self.removeFileIfPresent(file)
            again(entry, .unwritable)
        }
    }

    /// Takes up a transfer that ended early, after a pause that grows, until it is time to say so.
    private func again(_ entry: Entry, _ end: FileTransferEnd) {
        let id = entry.id
        if end == .replaced {
            DownloadPlace.clear(id)
            startedOver.insert(id)
            update(id) {
                $0.version = nil
                $0.status = .queued(progress: 0)
            }
        }
        guard end.isPassing else { return fail(id, reason(end, for: entry)) }
        guard let server = server(of: entry) else {
            // Nothing says yet where to ask. It goes on once the server is known.
            return update(id) { $0.status = .queued(progress: $0.status.progress ?? 0) }
        }
        guard let pause = patience[id, default: DownloadPatience()].pause() else { return fail(id, reason(end, for: entry)) }
        fetch(id, from: server, after: pause)
    }

    /// Looks the title up again, because a file that was replaced has another address.
    private func renew(_ id: String) {
        guard let entry = allEntries.first(where: { $0.id == id }), let server = server(of: entry), renewing.insert(id).inserted else { return }
        Task {
            defer {
                renewing.remove(id)
                // Without a file to ask for it waits until the server is back.
                if allEntries.first(where: { $0.id == id })?.item.firstPart != nil { pump() }
            }
            do throws(PlexError) {
                let item = try await PlexLibrary.metadata(context, server, ratingKey: entry.key.ratingKey)
                guard let part = item.firstPart?.part else {
                    if entry.item.firstPart == nil { fail(id, "\(server.name) no longer has a file for it.") }
                    return
                }
                if part.key != entry.item.firstPart?.part.key { DownloadPlace.clear(id) }
                update(id) { $0.item = item }
                saveManifest()
            } catch {
                Self.log.error("Could not look a download up again: \(error.userFacingMessage, privacy: .public)")
                if entry.item.firstPart == nil, !error.isTransient { fail(id, error.userFacingMessage) }
            }
        }
    }

    private func reason(_ end: FileTransferEnd, for entry: Entry) -> String {
        end.reason(server: entry.serverName ?? "your Plex server", isConverted: entry.copy != nil)
    }

    private func fail(_ id: String, _ reason: String) {
        guard let entry = allEntries.first(where: { $0.id == id }) else { return }
        Self.log.error("Download failed for \(id, privacy: .public): \(reason, privacy: .public)")
        finish(id, .failed(message: "\"\(entry.item.title)\" was not downloaded: \(reason)"))
    }

    private func finish(_ id: String, _ status: Status) {
        running[id] = nil
        patience[id] = nil
        unanswered.remove(id)
        startedOver.remove(id)
        update(id) { $0.status = status }
        if case .completed = status { DownloadPlace.clear(id) }
        saveManifest()
        #if os(iOS)
        if let entry = allEntries.first(where: { $0.id == id }) { notices.settled(entry, others: entries) }
        #endif
    }

    private func halt(_ id: String) {
        watches.removeValue(forKey: id)?.cancel()
        if let transfer = running.removeValue(forKey: id) { transfers.cancel(transfer.number) }
        patience[id] = nil
        unanswered.remove(id)
    }

    /// Stops what belongs to a profile that was left, and keeps its place for when that profile is back.
    func parkOtherProfiles() {
        for entry in allEntries where !entry.key.belongsTo(profileUUID: activeProfileUUID) && entry.status.progress != nil {
            let id = entry.id
            watches.removeValue(forKey: id)?.cancel()
            guard let transfer = running.removeValue(forKey: id) else { continue }
            update(id) { $0.status = .queued(progress: $0.status.progress ?? 0) }
            Task {
                guard let data = await transfers.stop(transfer.number), running[id] == nil, var kept = DownloadPlace.load(id) else { return }
                kept.data = data
                kept.save(id)
            }
        }
        saveManifest()
    }

    /// The system says nothing while it tries to reach a server that is gone.
    private func noticeSilence() {
        guard !isLeaving else { return }
        let silent = running.filter { $0.value.movedAt.duration(to: .now) > Self.patienceWithSilence }.keys
        for id in silent where !unanswered.contains(id) {
            unanswered.insert(id)
            if let entry = allEntries.first(where: { $0.id == id }) { onServerSilent?(entry.key.serverMachineIdentifier) }
        }
    }

    // MARK: Converted copies

    /// Has the server convert a file, or asks how far it is, for as long as the app runs.
    private func prepare(_ entry: Entry, on server: VerifiedServer) {
        let id = entry.id
        guard watches[id] == nil else { return }
        watches[id] = Task {
            while !Task.isCancelled, let entry = allEntries.first(where: { $0.id == id }) {
                do throws(PlexError) {
                    let known = entry.copy != nil
                    let copy = try await conversion(of: entry, on: server)
                    guard !Task.isCancelled else { return }
                    let outcome = try await copy.outcome(context, server) { progress in
                        unanswered.remove(id)
                        if case let .preparing(shown) = allEntries.first(where: { $0.id == id })?.status, shown != progress {
                            update(id) { $0.status = .preparing(progress: progress) }
                        }
                    }
                    guard !Task.isCancelled else { return }
                    switch outcome {
                    case .ready:
                        watches[id] = nil
                        unanswered.remove(id)
                        update(id) { $0.status = .queued(progress: 0) }
                        saveManifest()
                        return pump()
                    case .failed where known:
                        // It was gone when the app came back to it, so the server makes a new one.
                        update(id) { $0.copy = nil }
                    case let .failed(why):
                        watches[id] = nil
                        fail(id, "\(server.name) could not convert this file to one your device plays offline\(why.map { " (\($0))" } ?? ""). It still streams; try again later.")
                        return pump()
                    }
                } catch {
                    guard !Task.isCancelled else { return }
                    guard error.isTransient else {
                        watches[id] = nil
                        fail(id, error.userFacingMessage)
                        return pump()
                    }
                    unanswered.insert(id)
                    do { try await Task.sleep(for: Self.pauseBetweenAsking) } catch { return }
                }
            }
        }
    }

    private func conversion(of entry: Entry, on server: VerifiedServer) async throws(PlexError) -> OfflineConversion {
        if let copy = entry.copy { return copy }
        let copy = try await OfflineConversion.start(context, server, item: entry.item)
        if Task.isCancelled {
            discard(copy, on: server)
        } else {
            update(entry.id) { $0.copy = copy }
            saveManifest()
        }
        return copy
    }

    /// Tells the server that a copy has done its duty, again at the next start if it does not hear it now.
    private func drop(_ copy: OfflineConversion, of id: String, on server: VerifiedServer) {
        guard dropping.insert(id).inserted else { return }
        Task {
            defer { dropping.remove(id) }
            do throws(PlexError) {
                try await copy.discard(context, server)
            } catch {
                Self.log.error("Could not remove a prepared copy: \(error.userFacingMessage, privacy: .public)")
                if error.isTransient { return }
            }
            update(id) { if $0.copy == copy { $0.copy = nil } }
            saveManifest()
        }
    }

    /// Outlives a cancelled download, so the server never keeps converting for nobody.
    private func discard(_ copy: OfflineConversion, on server: VerifiedServer) {
        Task {
            do throws(PlexError) {
                try await copy.discard(context, server)
            } catch {
                Self.log.error("Could not remove a prepared copy: \(error.userFacingMessage, privacy: .public)")
            }
        }
    }
}
#endif
