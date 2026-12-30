#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import Security

/// One secret in the Keychain, on this device only and readable after the first unlock.
struct KeychainItem: Sendable {
    let service: String
    let account: String

    private var query: [String: Any] {
        [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account,
        ]
    }

    func load() -> Data? {
        var request = query
        request[kSecReturnData as String] = true
        request[kSecMatchLimit as String] = kSecMatchLimitOne
        var result: AnyObject?
        guard SecItemCopyMatching(request as CFDictionary, &result) == errSecSuccess else { return nil }
        return result as? Data
    }

    func save(_ data: Data) -> OSStatus {
        clear()
        var item = query
        item[kSecValueData as String] = data
        item[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
        return SecItemAdd(item as CFDictionary, nil)
    }

    func clear() {
        SecItemDelete(query as CFDictionary)
    }
}

/// Plex user token in the Keychain, scoped to the environment that issued it
/// (`Endpoints.credentialScope`) so switching to the emulator never sends a live Plex token.
struct TokenStore: Sendable {
    private static let service = "gg.multiplex.plex"
    private let item: KeychainItem

    init(scope: String) {
        item = KeychainItem(service: Self.service, account: "plex-user-token:\(scope)")
        // Pre-scoping builds stored one token whose environment is unknown; never reuse it.
        KeychainItem(service: Self.service, account: "plex-user-token").clear()
    }

    func load() -> String? {
        item.load().flatMap { String(data: $0, encoding: .utf8) }
    }

    /// Returns the Keychain status so callers can surface a failed save.
    @discardableResult
    func save(_ token: String) -> OSStatus {
        item.save(Data(token.utf8))
    }

    func clear() {
        item.clear()
    }
}

/// The account as it was last open, in the Keychain because it holds the servers' tokens.
struct KeptAccountStore: Sendable {
    private let item: KeychainItem

    init(scope: String) { item = KeychainItem(service: "gg.multiplex.plex", account: "last-account:\(scope)") }

    func load() -> KeptAccount? { item.load().flatMap { try? JSONDecoder().decode(KeptAccount.self, from: $0) } }

    /// Losing it costs the next start its head start, nothing else.
    func save(_ account: KeptAccount) {
        guard let data = try? JSONEncoder().encode(account) else { return }
        _ = item.save(data)
    }

    func clear() { item.clear() }
}

/// Where a download that broke off goes on. The system's record of that holds the request it was
/// made with, and so the server's token: it belongs in the Keychain, not in a file.
struct DownloadPlace: Codable, Sendable {
    private static let service = "gg.multiplex.downloads"
    private let server: URL
    private let token: String
    /// `nil` while the system is still fetching.
    var data: Data?

    init(on server: VerifiedServer) {
        self.server = server.uri
        token = server.accessToken
    }

    /// Whether the server still has the address and the token the place was reached with.
    func fits(_ server: VerifiedServer) -> Bool {
        self.server == server.uri && token == server.accessToken
    }

    private static func item(_ id: String) -> KeychainItem { KeychainItem(service: service, account: id) }

    static func load(_ id: String) -> DownloadPlace? {
        item(id).load().flatMap { try? JSONDecoder().decode(DownloadPlace.self, from: $0) }
    }

    /// Losing it costs a download its place, never the download.
    func save(_ id: String) {
        guard let data = try? JSONEncoder().encode(self) else { return }
        _ = Self.item(id).save(data)
    }

    static func clear(_ id: String) { item(id).clear() }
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
