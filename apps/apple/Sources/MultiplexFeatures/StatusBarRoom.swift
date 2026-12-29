#if os(iOS)
import SwiftUI
import UIKit

extension View {
    /// Keeps a screen below the status bar after the phone was held sideways.
    ///
    /// Held sideways, a phone with a Home button has no status bar. Turned back, iOS 26 shows it again
    /// but leaves the window's top inset at 0, in every app, and nothing makes it measure anew.
    func keepsStatusBarRoom() -> some View { background { StatusBarRoom().accessibilityHidden(true) } }
}

private struct StatusBarRoom: UIViewControllerRepresentable {
    func makeUIViewController(context: Context) -> Controller { Controller() }
    func updateUIViewController(_ controller: Controller, context: Context) {}

    final class Controller: UIViewController {
        override func loadView() {
            view = UIView()
            view.isUserInteractionEnabled = false
        }

        override func viewIsAppearing(_ animated: Bool) {
            super.viewIsAppearing(animated)
            makeRoom()
        }

        override func viewWillTransition(to size: CGSize, with coordinator: any UIViewControllerTransitionCoordinator) {
            super.viewWillTransition(to: size, with: coordinator)
            coordinator.animate { [weak self] _ in self?.makeRoom() } completion: { [weak self] _ in self?.makeRoom() }
        }

        /// Gives the whole screen the inset that the window lacks, or takes it back.
        private func makeRoom() {
            guard let window = view.window, let bar = window.windowScene?.statusBarManager else { return }
            let isLacking = window.safeAreaInsets.top == 0 && !bar.isStatusBarHidden
            var screen: UIViewController = self
            while let parent = screen.parent { screen = parent }
            let room = isLacking ? bar.statusBarFrame.height : 0
            if screen.additionalSafeAreaInsets.top != room { screen.additionalSafeAreaInsets.top = room }
        }
    }
}
#endif
