#if os(iOS)
import AuthenticationServices
import UIKit

/// Plex's sign-in page in the system's browser sheet. It shares Safari's cookies, so someone
/// already signed in to Plex there need not type a password.
@MainActor
final class SignInSheet {
    private final class Anchor: NSObject, ASWebAuthenticationPresentationContextProviding {
        let window: UIWindow

        init(_ window: UIWindow) { self.window = window }

        func presentationAnchor(for session: ASWebAuthenticationSession) -> ASPresentationAnchor { window }
    }

    /// The session itself does not keep its anchor.
    private var showing: (session: ASWebAuthenticationSession, anchor: Anchor)?
    /// Which page the answers are for: closing one to open another says nothing about the new one.
    private var opened = 0

    func open(_ page: URL, onReturn: @escaping @MainActor () -> Void, onClosed: @escaping @MainActor () -> Void) {
        close()
        // Without a window in front the button under the sheet opens the page later.
        guard let window = Self.window else { return }
        let current = opened
        let session = ASWebAuthenticationSession(url: page, callback: .customScheme("multiplex")) { [weak self] _, error in
            let isClosed = (error as? ASWebAuthenticationSessionError)?.code == .canceledLogin
            Task { @MainActor in
                guard let self, self.opened == current else { return }
                self.showing = nil
                if isClosed { onClosed() } else { onReturn() }
            }
        }
        let anchor = Anchor(window)
        session.presentationContextProvider = anchor
        session.prefersEphemeralWebBrowserSession = false
        showing = (session, anchor)
        session.start()
    }

    /// Plex's page ends by saying that it may be closed, so the app closes it once it is signed in. That
    /// is not the person closing it, so nobody is told.
    func close() {
        opened += 1
        showing?.session.cancel()
        showing = nil
    }

    private static var window: UIWindow? {
        let scenes = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }
        return (scenes.first { $0.activationState == .foregroundActive } ?? scenes.first)?.keyWindow
    }
}
#endif
