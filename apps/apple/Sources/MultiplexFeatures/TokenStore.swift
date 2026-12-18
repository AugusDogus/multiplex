#if os(iOS) || os(tvOS)
import Foundation
import Security

/// Plex user token in the Keychain (this device only, after first unlock).
struct TokenStore: Sendable {
    let service = "gg.multiplex.plex"
    let account = "plex-user-token"

    private var query: [String: Any] {
        [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account,
        ]
    }

    func load() -> String? {
        var request = query
        request[kSecReturnData as String] = true
        request[kSecMatchLimit as String] = kSecMatchLimitOne
        var result: AnyObject?
        guard SecItemCopyMatching(request as CFDictionary, &result) == errSecSuccess,
              let data = result as? Data
        else { return nil }
        return String(data: data, encoding: .utf8)
    }

    /// Returns the Keychain status so callers can surface a failed save.
    @discardableResult
    func save(_ token: String) -> OSStatus {
        SecItemDelete(query as CFDictionary)
        var item = query
        item[kSecValueData as String] = Data(token.utf8)
        item[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
        return SecItemAdd(item as CFDictionary, nil)
    }

    func clear() {
        SecItemDelete(query as CFDictionary)
    }
}

/// Stable per-install `X-Plex-Client-Identifier`.
enum InstallIdentity {
    static func clientIdentifier(defaults: UserDefaults = .standard) -> String {
        let key = "gg.multiplex.clientIdentifier"
        if let existing = defaults.string(forKey: key) { return existing }
        let created = UUID().uuidString
        defaults.set(created, forKey: key)
        return created
    }
}
#endif
