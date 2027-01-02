/// The rows of a page in the order they are on screen. An answer that comes late adds a row only under what the
/// viewer sees; one that belongs above or between waits until they look away.
public struct SettledRows<ID: Hashable & Sendable>: Sendable, Equatable {
    public private(set) var shown: [ID] = []
    /// What there is now, in its own order.
    private var now: [ID] = []

    public init() {}

    /// Rows that belong above something on screen, and so are not shown yet.
    public var waiting: [ID] { now.filter { !shown.contains($0) } }

    /// - Parameter seen: The rows on screen; none while the page itself is not, or when the viewer asked for news.
    public mutating func settle(_ rows: [ID], seen: Set<ID>) {
        now = rows
        let places = Dictionary(rows.enumerated().map { ($1, $0) }, uniquingKeysWith: { first, _ in first })
        guard let last = shown.lastIndex(where: { seen.contains($0) && places[$0] != nil }) else { return shown = rows }
        let held = shown[...last].filter { places[$0] != nil }
        let end = held.compactMap { places[$0] }.max() ?? -1
        shown = held + rows[(end + 1)...]
    }

    /// Shows everything in its own place.
    public mutating func takeAll() { shown = now }
}
