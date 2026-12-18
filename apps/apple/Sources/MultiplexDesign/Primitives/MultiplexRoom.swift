#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Watch Together room: seats, bounded chat, reaction bar and reaction bursts.
/// Value types only, so the primitive stays independent of the protocol core.
public struct MultiplexRoom: View {
    public struct Seat: Identifiable, Sendable, Equatable {
        public let id: String
        public let name: String
        public let isReady: Bool?
        public let isHost: Bool

        public init(id: String, name: String, isReady: Bool?, isHost: Bool) {
            self.id = id
            self.name = name
            self.isReady = isReady
            self.isHost = isHost
        }
    }

    public struct Message: Identifiable, Sendable, Equatable {
        public let id: String
        public let author: String
        public let body: String
        public let isMine: Bool

        public init(id: String, author: String, body: String, isMine: Bool) {
            self.id = id
            self.author = author
            self.body = body
            self.isMine = isMine
        }
    }

    public struct Burst: Identifiable, Sendable, Equatable {
        public let id: String
        public let reaction: String

        public init(id: String, reaction: String) {
            self.id = id
            self.reaction = reaction
        }
    }

    /// Typed reaction names carried on the wire, rendered as glyphs on every tier.
    public static let reactions: [(name: String, glyph: String)] = [
        ("popcorn", "🍿"), ("heart", "❤️"), ("laugh", "😂"), ("wow", "😮"), ("fire", "🔥"), ("clap", "👏"),
    ]

    public static func glyph(for reaction: String) -> String {
        reactions.first { $0.name == reaction }?.glyph ?? "✨"
    }

    let seats: [Seat]
    let messages: [Message]
    let bursts: [Burst]
    let canChat: Bool
    let onSend: (String) -> Void
    let onReact: (String) -> Void
    @State private var draft = ""
    @Environment(\.multiplexTheme) private var theme

    public init(
        seats: [Seat],
        messages: [Message],
        bursts: [Burst],
        canChat: Bool = true,
        onSend: @escaping (String) -> Void,
        onReact: @escaping (String) -> Void
    ) {
        self.seats = seats
        self.messages = messages
        self.bursts = bursts
        self.canChat = canChat
        self.onSend = onSend
        self.onReact = onReact
    }

    public var body: some View {
        VStack(alignment: .leading, spacing: theme.gap) {
            seatRow
            chat
            reactionBar
        }
        .padding(theme.gap)
        .overlay(alignment: .bottomTrailing) {
            ZStack {
                ForEach(bursts.suffix(MultiplexTokens.Primitive.reactionMaxConcurrent)) { burst in
                    ReactionBurst(glyph: Self.glyph(for: burst.reaction)).id(burst.id)
                }
            }
            .allowsHitTesting(false)
            .accessibilityHidden(true)
        }
    }

    private var seatRow: some View {
        let avatar = theme.vh(MultiplexTokens.Primitive.roomAvatarVh)
        return ScrollView(.horizontal) {
            HStack(spacing: theme.gap / 2) {
                ForEach(seats.prefix(MultiplexTokens.Primitive.roomSeatsMax)) { seat in
                    VStack(spacing: theme.gap / 4) {
                        Text(seat.name.prefix(1).uppercased())
                            .font(theme.font(.title))
                            .frame(width: avatar, height: avatar)
                            .background(theme.palette.surface3.color, in: Circle())
                            .overlay {
                                Circle().strokeBorder(ringColor(seat), lineWidth: CGFloat(MultiplexTokens.Focus.outlineWidthPx))
                            }
                        Text(seat.name).font(theme.font(.overline)).lineLimit(1)
                    }
                    .frame(width: avatar * 2)
                    .accessibilityElement(children: .combine)
                    .accessibilityLabel("\(seat.name)\(seat.isHost ? ", host" : "")\(seat.isReady == true ? ", ready" : "")")
                    #if os(tvOS)
                    .focusable()
                    #endif
                }
            }
        }
        .scrollIndicators(.hidden)
    }

    private func ringColor(_ seat: Seat) -> Color {
        if seat.isHost { return theme.palette.host.color }
        switch seat.isReady {
        case true?: return theme.palette.syncActive.color
        case false?: return theme.palette.warning.color
        case nil: return theme.palette.offline.color
        }
    }

    private var chat: some View {
        ScrollViewReader { proxy in
            ScrollView {
                LazyVStack(alignment: .leading, spacing: theme.gap / 3) {
                    ForEach(messages.suffix(MultiplexTokens.Primitive.chatMaxMessages)) { message in
                        let author = Text(message.author)
                            .foregroundStyle(message.isMine ? theme.palette.accent.color : theme.palette.host.color)
                        Text("\(author)  \(message.body)")
                            .font(theme.font(.caption))
                            .id(message.id)
                    }
                }
            }
            .onChange(of: messages.last?.id) { _, last in
                guard let last else { return }
                proxy.scrollTo(last, anchor: .bottom)
            }
        }
        .safeAreaInset(edge: .bottom) {
            if canChat {
                HStack(spacing: theme.gap / 2) {
                    TextField("Message the room", text: $draft)
                        .onSubmit(send)
                        .submitLabel(.send)
                    Button("Send", systemImage: "paperplane.fill", action: send)
                        .labelStyle(.iconOnly)
                        .disabled(draft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                }
                .padding(theme.gap / 2)
                .multiplexGlass(in: Capsule(), interactive: true)
            }
        }
    }

    private var reactionBar: some View {
        HStack(spacing: theme.gap / 2) {
            ForEach(Self.reactions, id: \.name) { reaction in
                Button(reaction.glyph) { onReact(reaction.name) }
                    .font(theme.font(.title))
                    .accessibilityLabel("React \(reaction.name)")
            }
        }
        .multiplexGlassButton()
        #if os(tvOS)
        .focusSection()
        #endif
    }

    private func send() {
        let body = draft.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !body.isEmpty else { return }
        onSend(body)
        draft = ""
    }
}

/// `reactionParticles` glyphs rising and fading over `reactionDurationMs` on the token curve.
/// Reduced motion shows a single glyph that fades in place.
private struct ReactionBurst: View {
    let glyph: String
    @State private var progress: CGFloat = 0
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    var body: some View {
        let count = reduceMotion ? 1 : MultiplexTokens.Primitive.reactionParticles
        let rise = theme.vh(MultiplexTokens.Primitive.roomAvatarVh) * 4
        ZStack {
            ForEach(0..<count, id: \.self) { index in
                let angle = Double(index) / Double(max(count, 1)) * 2 * .pi
                Text(glyph)
                    .font(theme.font(.title))
                    .offset(
                        x: reduceMotion ? 0 : CGFloat(cos(angle)) * rise / 3 * progress,
                        y: reduceMotion ? 0 : -rise * progress
                    )
                    .opacity(Double(1 - progress))
            }
        }
        .onAppear {
            let easing = MultiplexTokens.Motion.easing
            let duration = Double(MultiplexTokens.Primitive.reactionDurationMs) / 1000
            withAnimation(.timingCurve(easing.x1, easing.y1, easing.x2, easing.y2, duration: duration)) {
                progress = 1
            }
        }
    }
}
#endif
