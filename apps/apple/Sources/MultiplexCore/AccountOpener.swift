/// Everything Home opens with.
public struct OpenedAccount<Home: Sendable>: Sendable {
    public let session: PlexSession
    public let server: VerifiedServer
    /// Every server that answered, `server` among them.
    public let servers: [VerifiedServer]
    public let home: Home
}

/// One try at a time to go from a saved sign-in to Home. Only plex.tv can refuse the sign-in.
public enum AccountOpener {
    /// Opens the account of `token` on `preferred`, or on the first server that answers when the
    /// account does not have that one. Another server never stands in for one that does not answer.
    /// - Parameters:
    ///   - tries: How many failed before: a slow server gets longer each time.
    ///   - onFound: Hears which servers the account has, before the one that is wanted opens.
    ///   - load: Reads what Home needs. Throwing means that the server cannot be opened now.
    @MainActor
    public static func open<Home: Sendable>(
        _ ctx: PlexContext,
        token: String,
        preferred: String?,
        tries: Int = 0,
        onSignedIn: @MainActor (PlexSession) -> Void = { _ in },
        onFound: @MainActor (ServerSurvey) -> Void = { _ in },
        load: @MainActor (PlexSession, VerifiedServer, [VerifiedServer]) async throws(PlexError) -> Home
    ) async -> Attempt<OpenedAccount<Home>> {
        let session: PlexSession
        do throws(PlexError) {
            session = try await PlexAuth.signIn(ctx, token: token)
        } catch {
            return ofPlex(error)
        }
        if !Task.isCancelled { onSignedIn(session) }
        let opened = await openServer(ctx, session, preferred: preferred, tries: tries, onFound: onFound, load: load)
        // plex.tv may have a newer access token for a server that refuses this one.
        guard case let .failed(why) = opened, why.why == .refused else { return opened }
        return await openServer(ctx, session, preferred: preferred, tries: tries, onFound: onFound, load: load)
    }

    @MainActor
    private static func openServer<Home: Sendable>(
        _ ctx: PlexContext,
        _ session: PlexSession,
        preferred: String?,
        tries: Int,
        onFound: @MainActor (ServerSurvey) -> Void,
        load: @MainActor (PlexSession, VerifiedServer, [VerifiedServer]) async throws(PlexError) -> Home
    ) async -> Attempt<OpenedAccount<Home>> {
        let survey: ServerSurvey
        do throws(PlexError) {
            survey = try await Discovery.survey(ctx, token: session.token, timeout: ReconnectTiming.identityTimeout(tries))
        } catch {
            return ofPlex(error)
        }
        if !Task.isCancelled { onFound(survey) }
        if let wanted = survey.unreachable.first(where: { $0.machineIdentifier == preferred }) {
            return .failed(.ofUnverified(wanted, survey))
        }
        guard let server = survey.verified.first(where: { $0.machineIdentifier == preferred }) ?? survey.verified.first else {
            return .failed(survey.unreachable.first.map { .ofUnverified($0, survey) } ?? Unreached(.noServers))
        }
        do throws(PlexError) {
            let home = try await load(session, server, survey.verified)
            return .opened(OpenedAccount(session: session, server: server, servers: survey.verified, home: home))
        } catch {
            return .failed(.ofServer(server, survey, error))
        }
    }

    private static func ofPlex<Home>(_ error: PlexError) -> Attempt<OpenedAccount<Home>> {
        Unreached.ofPlex(error).map { .failed($0) } ?? .refused
    }
}
