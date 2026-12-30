#if os(iOS)
import MultiplexCore
import os
import UIKit
import UserNotifications

/// What the viewer hears of downloads while another app is in front. An app that is suspended
/// cannot count along, so the notice says how far a download was and what goes on without the app.
@MainActor
final class DownloadNotices: NSObject {
    private static let going = "gg.multiplex.downloads.going"
    private static let goingSeveral = "gg.multiplex.downloads.going-several"
    private static let cancel = "gg.multiplex.downloads.cancel"
    private static let log = Logger(subsystem: "gg.multiplex", category: "DownloadNotices")

    var onCancel: (() -> Void)?
    var onOpen: (() -> Void)?
    private var center: UNUserNotificationCenter { .current() }
    private var isAway: Bool { UIApplication.shared.applicationState == .background }

    /// Has to happen while the app starts, or a button pressed in a notice is lost.
    func listen() {
        center.delegate = self
        center.setNotificationCategories(Set([(Self.going, "Cancel"), (Self.goingSeveral, "Cancel All")].map { category, title in
            UNNotificationCategory(
                identifier: category,
                actions: [UNNotificationAction(identifier: Self.cancel, title: title, options: .destructive)],
                intentIdentifiers: []
            )
        }))
    }

    /// Asks once, when the first download starts. Downloads do not depend on the answer.
    func ask() {
        Task {
            do {
                _ = try await center.requestAuthorization(options: [.alert, .sound])
            } catch {
                Self.log.error("Could not ask for notices: \(error.localizedDescription, privacy: .public)")
            }
        }
    }

    /// Says what goes on without the app, or nothing when nothing does.
    func leave(_ entries: [DownloadEntry]) {
        let going = entries.filter { $0.status.progress != nil }
        guard let first = going.first else { return back() }
        let preparing = going.count { if case .preparing = $0.status { true } else { false } }
        let content = UNMutableNotificationContent()
        content.title = going.count == 1 ? first.item.noticeTitle : "\(going.count) downloads"
        content.body = if preparing == going.count {
            "Your Plex server is preparing \(going.count == 1 ? "it" : "them"). Open Multiplex later to download \(going.count == 1 ? "it" : "them")."
        } else if going.count == 1, let progress = first.status.progress {
            "\(Int((progress * 100).rounded(.down)))% downloaded when you left. It goes on while you use other apps."
        } else if preparing > 0 {
            "They go on while you use other apps, except \(preparing) that your Plex server is still preparing. Open Multiplex later for \(preparing == 1 ? "it" : "those")."
        } else {
            "They go on while you use other apps."
        }
        content.categoryIdentifier = going.count == 1 ? Self.going : Self.goingSeveral
        content.interruptionLevel = .passive
        post(content, as: Self.going)
    }

    func back() {
        center.removeDeliveredNotifications(withIdentifiers: [Self.going])
        center.removePendingNotificationRequests(withIdentifiers: [Self.going])
    }

    /// Says what became of a download, unless the viewer is looking at the app.
    func settled(_ entry: DownloadEntry, others: [DownloadEntry]) {
        guard isAway else { return }
        let content = UNMutableNotificationContent()
        switch entry.status {
        case .completed:
            content.title = entry.item.noticeTitle
            content.body = "Downloaded to this device"
        case let .failed(message):
            content.title = "Download failed"
            content.body = message
        case .queued, .preparing, .downloading, .removed: return
        }
        content.sound = .default
        post(content, as: entry.id)
        leave(others)
    }

    func forget(_ id: String) {
        center.removeDeliveredNotifications(withIdentifiers: [id])
    }

    private func post(_ content: UNNotificationContent, as id: String) {
        Task {
            do {
                try await center.add(UNNotificationRequest(identifier: id, content: content, trigger: nil))
            } catch {
                Self.log.error("Could not show a notice: \(error.localizedDescription, privacy: .public)")
            }
        }
    }
}

extension DownloadNotices: UNUserNotificationCenterDelegate {
    /// Not the `async` form: that one answers on another thread, and UIKit ends the app for it.
    nonisolated func userNotificationCenter(
        _ center: UNUserNotificationCenter,
        didReceive response: UNNotificationResponse,
        withCompletionHandler completionHandler: @escaping () -> Void
    ) {
        let action = response.actionIdentifier
        MainActor.assumeIsolated {
            switch action {
            case Self.cancel: onCancel?()
            case UNNotificationDefaultActionIdentifier: onOpen?()
            default: break
            }
        }
        completionHandler()
    }
}

private extension MediaItem {
    var noticeTitle: String { detailTitle == title ? title : "\(detailTitle) · \(title)" }
}
#endif
