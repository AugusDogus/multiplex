/// Something that went wrong, as a viewer reads it: what happened, what is still fine and what to
/// do. `details` is the technical part, shown only to whoever asks for it.
public struct Problem: Sendable, Equatable, ExpressibleByStringInterpolation {
    public let message: String
    public let details: String?

    public init(_ message: String, details: String? = nil) {
        self.message = message
        self.details = details
    }

    /// `context` says what did not work and what that leaves as it was; `error` why, and what to do.
    public init(_ error: PlexError, after context: String? = nil) {
        self.init([context, error.userFacingMessage].compactMap(\.self).joined(separator: " "), details: error.description)
    }

    public init(stringLiteral message: String) {
        self.init(message)
    }

    /// The same problem, after what it kept from happening.
    public func after(_ context: String) -> Problem {
        Problem("\(context) \(message)", details: details)
    }
}
