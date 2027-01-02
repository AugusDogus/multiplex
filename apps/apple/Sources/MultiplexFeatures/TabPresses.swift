#if os(iOS)
import SwiftUI
import UIKit

extension View {
    /// Runs `action` when the tab at `index` is pressed, and keeps the page that is open selected.
    ///
    /// SwiftUI can only go to a tab and back again. While an iPad's sidebar closes, that leaves the page without the
    /// tab bar's room at the top until another tab is opened.
    func opensInsteadOfTab(at index: Int, action: @escaping () -> Void) -> some View {
        background { TabPresses(index: index, action: action).accessibilityHidden(true) }
    }
}

private struct TabPresses: UIViewControllerRepresentable {
    let index: Int
    let action: () -> Void

    func makeUIViewController(context: Context) -> Controller { Controller(Gate(index: index, action: action)) }
    func updateUIViewController(_ controller: Controller, context: Context) { controller.gate.action = action }

    final class Controller: UIViewController {
        let gate: Gate

        init(_ gate: Gate) {
            self.gate = gate
            super.init(nibName: nil, bundle: nil)
        }

        @available(*, unavailable) required init?(coder: NSCoder) { nil }

        override func loadView() {
            view = UIView()
            view.isUserInteractionEnabled = false
        }

        override func viewIsAppearing(_ animated: Bool) {
            super.viewIsAppearing(animated)
            var screen: UIViewController = self
            while let parent = screen.parent { screen = parent }
            guard let tabs = Self.tabs(in: screen), tabs.delegate !== gate else { return }
            gate.next = tabs.delegate
            tabs.delegate = gate
        }

        private static func tabs(in controller: UIViewController) -> UITabBarController? {
            if let tabs = controller as? UITabBarController { return tabs }
            for child in controller.children {
                if let tabs = tabs(in: child) { return tabs }
            }
            return nil
        }
    }

    /// Stands before SwiftUI's own delegate, and leaves everything but that one press to it.
    final class Gate: NSObject, UITabBarControllerDelegate {
        let index: Int
        var action: () -> Void
        weak var next: (any UITabBarControllerDelegate)?

        init(index: Int, action: @escaping () -> Void) {
            self.index = index
            self.action = action
        }

        func tabBarController(_ tabs: UITabBarController, shouldSelect page: UIViewController) -> Bool {
            guard tabs.viewControllers?.firstIndex(of: page) == index else {
                return next?.tabBarController?(tabs, shouldSelect: page) ?? true
            }
            action()
            return false
        }

        override func responds(to selector: Selector!) -> Bool {
            super.responds(to: selector) || next?.responds(to: selector) == true
        }

        override func forwardingTarget(for selector: Selector!) -> Any? { next }
    }
}
#endif
