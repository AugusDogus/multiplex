#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Options, pickers and long text, sliding in from the right over the dimmed page.
struct TVPanel<Content: View>: View {
    let title: String
    var detail: String?
    /// What is worth knowing before choosing.
    var note: String?
    @ViewBuilder let content: () -> Content
    @State private var isShown = false
    @State private var stage = TVStage()
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    var body: some View {
        ZStack(alignment: .trailing) {
            theme.palette.canvas.color
                .opacity(isShown ? MultiplexTokens.Primitive.sheetScrimOpacity : 0)
            VStack(alignment: .leading, spacing: theme.gap) {
                VStack(alignment: .leading, spacing: 0) {
                    Text(title)
                        .font(theme.font(.title))
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .lineLimit(2)
                        .accessibilityAddTraits(.isHeader)
                    if let detail {
                        Text(detail)
                            .font(theme.font(.overline))
                            .foregroundStyle(theme.palette.textSecondary.color)
                            .lineLimit(2)
                    }
                }
                .padding(.horizontal, theme.gap * 0.75)
                if let note { TVPanelNote(text: note) }
                ScrollView {
                    VStack(alignment: .leading, spacing: theme.gap / 4) { content() }
                }
                .scrollIndicators(.hidden)
                .focusSection()
            }
            .padding(.horizontal, theme.gap)
            .padding(.vertical, theme.gap * 1.5)
            .frame(width: TVFrame.panel)
            .frame(maxHeight: .infinity, alignment: .top)
            .multiplexGlass(in: RoundedRectangle(cornerRadius: theme.sheetRadius * 2))
            .padding(theme.gap)
            .offset(x: isShown || reduceMotion ? 0 : TVFrame.panel + theme.gap * 2)
            .opacity(isShown || !reduceMotion ? 1 : 0)
        }
        .ignoresSafeArea()
        .environment(stage)
        // The row that is chosen, or else the first, takes focus once it has slid in, and again when a choice replaces the rows.
        .task(id: title) {
            try? await Task.sleep(for: .milliseconds(Int(MultiplexTokens.Motion.sheetMs)))
            await stage.requestFocus()
        }
        .onAppear { withAnimation(.easeOut(duration: Double(MultiplexTokens.Motion.sheetMs) / 1000)) { isShown = true } }
    }
}

extension View {
    /// Presents a side panel. The system keeps focus inside it and Back closes it.
    func tvPanel<Item: Identifiable>(item: Binding<Item?>, @ViewBuilder content: @escaping (Item) -> some View) -> some View {
        modifier(TVPanelHost(item: item, panel: content))
    }
}

private struct TVPanelHost<Item: Identifiable, Panel: View>: ViewModifier {
    @Binding var item: Item?
    @ViewBuilder let panel: (Item) -> Panel
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    func body(content: Content) -> some View {
        content.fullScreenCover(item: $item) { item in
            panel(item)
                .environment(app)
                .environment(\.multiplexTheme, theme)
                .presentationBackground(.clear)
        }
        // The panel slides itself; the cover underneath must not add its own motion.
        .transaction(value: item?.id) { $0.disablesAnimations = true }
    }
}

/// A line of text in a panel, which takes no focus.
struct TVPanelNote: View {
    let text: String
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        Text(text)
            .font(theme.font(.overline))
            .foregroundStyle(theme.palette.textSecondary.color)
            .fixedSize(horizontal: false, vertical: true)
            .padding(.horizontal, theme.gap * 0.75)
    }
}

/// One choice in a panel.
struct TVPanelRow: View {
    let title: String
    var detail: String?
    var symbol: String?
    /// `nil` for rows that do something rather than choose something.
    var isSelected: Bool?
    let action: () -> Void
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        Button(action: action) {
            HStack(spacing: theme.gap / 2) {
                if let symbol { Image(systemName: symbol).frame(width: theme.gap) }
                Text(title).font(theme.font(.caption).weight(.semibold)).lineLimit(2)
                Spacer(minLength: theme.gap / 2)
                if let detail { Text(detail).font(theme.font(.overline)).opacity(0.7).lineLimit(1) }
                if isSelected == true { Image(systemName: "checkmark").font(theme.font(.caption).weight(.semibold)) }
            }
        }
        .buttonStyle(TVRowStyle())
        .modifier(OffersFocus(isChosen: isSelected == true))
        .accessibilityAddTraits(isSelected == true ? .isSelected : [])
    }
}

/// Words to type: the row shows them, and a press opens the system's keyboard. The system's own field is glass,
/// which blurs its words on a panel once it has focus, and in an alert it draws them white on white.
struct TVTextRow: View {
    let prompt: String
    @Binding var text: String
    var isSecure = false
    @State private var isTyping = false
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        Button { isTyping = true } label: {
            HStack(spacing: theme.gap / 2) {
                Text(text.isEmpty ? prompt : isSecure ? String(repeating: "•", count: text.count) : text)
                    .font(theme.font(.caption).weight(.semibold))
                    .lineLimit(1)
                Spacer(minLength: 0)
                Image(systemName: "keyboard")
            }
        }
        .buttonStyle(TVRowStyle())
        .background(theme.palette.textPrimary.color.opacity(0.14), in: RoundedRectangle(cornerRadius: theme.sheetRadius))
        .background { if isTyping { TVKeyboard(prompt: prompt, text: $text, isSecure: isSecure, isOpen: $isTyping) } }
        .accessibilityLabel(prompt)
        .accessibilityValue(isSecure ? "\(text.count) digits" : text)
    }
}

/// The system's keyboard over the whole screen, for as long as this is there. Only a text field can open it, and that
/// one is never seen.
private struct TVKeyboard: UIViewRepresentable {
    let prompt: String
    @Binding var text: String
    let isSecure: Bool
    @Binding var isOpen: Bool

    final class Field: UITextField {
        /// Focus is for the row in front of it.
        override var canBecomeFocused: Bool { false }

        override func didMoveToWindow() {
            super.didMoveToWindow()
            if window != nil { becomeFirstResponder() }
        }
    }

    final class Coordinator: NSObject, UITextFieldDelegate {
        let keyboard: TVKeyboard
        init(_ keyboard: TVKeyboard) { self.keyboard = keyboard }

        func textFieldDidEndEditing(_ field: UITextField) {
            keyboard.text = field.text ?? ""
            keyboard.isOpen = false
        }
    }

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    func makeUIView(context: Context) -> Field {
        let field = Field()
        field.delegate = context.coordinator
        field.alpha = 0
        field.isAccessibilityElement = false
        field.placeholder = prompt
        field.isSecureTextEntry = isSecure
        field.keyboardType = isSecure ? .numberPad : .default
        field.text = text
        return field
    }

    func updateUIView(_ field: Field, context: Context) {}
}

/// The panel for whatever the router asks for.
struct TVSheetPanel: View {
    let sheet: AppSheet
    @Environment(AppModel.self) private var app

    var body: some View {
        switch sheet {
        case let .invite(item):
            TVFriendPanel(
                title: WatchTogetherCopy.title, detail: item.detailTitle,
                confirm: { WatchTogetherCopy.createRoom(inviting: $0) }, allowsNobody: true
            ) { friends in Task { await app.room.start(watching: item, invite: friends) } }
        case .roomInvite:
            TVFriendPanel(
                title: WatchTogetherCopy.inviteFriends, detail: app.room.room?.title,
                confirm: { WatchTogetherCopy.sendInvites(count: $0) }, allowsNobody: false
            ) { friends in Task { await app.room.invite(friends) } }
        case let .playlist(item):
            TVPlaylistPanel(item: item)
        case let .info(item):
            TVInfoPanel(item: item)
        case .playback:
            TVPlaybackPanel()
        case .about:
            TVAboutPanel()
        case .servers:
            TVServerPanel()
        case .switchServer:
            TVSwitchServerPanel()
        case .account, .libraries, .continueWatching:
            // Pages of their own on Apple TV.
            EmptyView()
        }
    }
}

/// Picks friends for a new room, or for the one that is open.
struct TVFriendPanel: View {
    let title: String
    let detail: String?
    let confirm: (Int) -> String
    let allowsNobody: Bool
    let send: ([Int]) -> Void
    @State private var chosen: Set<Int> = []
    @Environment(AppModel.self) private var app
    @Environment(\.dismiss) private var dismiss
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        TVPanel(title: title, detail: detail) {
            if allowsNobody || !chosen.isEmpty {
                TVPanelRow(title: confirm(chosen.count), symbol: "person.2.fill") {
                    dismiss()
                    send(chosen.sorted())
                }
            }
            if app.friends.isEmpty {
                Text(WatchTogetherCopy.noFriends)
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .padding(theme.gap * 0.75)
            }
            ForEach(app.friends) { friend in
                TVPanelRow(title: friend.displayName, detail: friend.username, isSelected: chosen.contains(friend.id)) {
                    chosen.formSymmetricDifference([friend.id])
                }
            }
        }
    }
}

/// Adds an item to a new playlist or an existing one of its kind.
private struct TVPlaylistPanel: View {
    let item: MediaItem
    @State private var name = ""
    @State private var isNaming = false
    @State private var isSaving = false
    @Environment(AppModel.self) private var app
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        if isNaming {
            let title = name.trimmingCharacters(in: .whitespacesAndNewlines)
            TVPanel(title: "New Playlist", detail: "\"\(item.title)\" will be its first item.") {
                TVTextRow(prompt: "Playlist name", text: $name)
                TVPanelRow(title: "Create", symbol: "plus") { save { await app.createPlaylist(titled: title, with: item) } }
                    .disabled(title.isEmpty)
                    .opacity(title.isEmpty ? MultiplexTokens.Primitive.sheetScrimOpacity : 1)
                TVPanelRow(title: "Cancel", symbol: "xmark") { isNaming = false }
            }
            .onExitCommand { isNaming = false }
        } else {
            TVPanel(title: "Add to Playlist", detail: item.detailTitle) {
                TVPanelRow(title: "New Playlist", symbol: "plus") {
                    name = item.detailTitle
                    isNaming = true
                }
                if let kind = PlexPlaylist.kind(for: item) {
                    ForEach(app.playlists(of: kind).filter { !$0.smart }) { playlist in
                        TVPanelRow(title: playlist.title, detail: playlist.leafCount.map(MediaFormat.itemCount), symbol: "list.bullet") {
                            save { await app.add(item, to: playlist) }
                        }
                    }
                }
            }
        }
    }

    private func save(_ work: @escaping () async -> Bool) {
        guard !isSaving else { return }
        isSaving = true
        Task {
            // A failure is reported by a notice over the page, so the panel closes either way.
            _ = await work()
            dismiss()
        }
    }
}

/// The whole summary, then each version of the item with its files and streams.
private struct TVInfoPanel: View {
    let item: MediaItem
    @State private var full: MediaItem?
    /// The kinds of tracks that are unfolded, by version, file and kind.
    @State private var open: Set<[String]> = []
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let shown = full ?? item
        TVPanel(title: shown.detailTitle, detail: shown.detailSubtitle) {
            if let summary = shown.summary, !summary.isEmpty { paragraph(summary) }
            ForEach(shown.versions) { version in
                facts(version.label, version.facts)
                ForEach(version.files) { file in
                    facts("File", file.facts)
                    ForEach(file.groups) { group in
                        let place = ["\(version.id)", "\(file.id)", group.kind.rawValue]
                        if group.folds {
                            TVPanelRow(title: group.kind.rawValue, detail: group.summary, symbol: open.contains(place) ? "chevron.down" : "chevron.right") {
                                open.formSymmetricDifference([place])
                            }
                        }
                        if !group.folds || open.contains(place) {
                            ForEach(group.tracks) { facts("\($0.kind): \($0.title)", $0.facts) }
                        }
                    }
                }
            }
        }
        .task { full = await app.metadata(for: item.ratingKey) }
    }

    private func paragraph(_ text: String) -> some View {
        Text(text)
            .font(theme.font(.caption))
            .foregroundStyle(theme.palette.textPrimary.color)
            .modifier(ReadableBlock())
    }

    private func facts(_ title: String, _ facts: [MediaFact]) -> some View {
        VStack(alignment: .leading, spacing: theme.gap / 4) {
            Text(title)
                .font(theme.font(.caption).weight(.semibold))
                .foregroundStyle(theme.palette.textPrimary.color)
            ForEach(facts) { fact in
                HStack {
                    Text(fact.label).foregroundStyle(theme.palette.textSecondary.color)
                    Spacer()
                    Text(fact.value).foregroundStyle(theme.palette.textPrimary.color)
                }
                .font(theme.font(.overline))
                .accessibilityElement(children: .combine)
            }
        }
        .modifier(ReadableBlock())
    }

    /// Text only scrolls on tvOS when something in it can take focus.
    private struct ReadableBlock: ViewModifier {
        @FocusState private var isFocused: Bool
        @Environment(\.multiplexTheme) private var theme

        func body(content: Content) -> some View {
            content
                .padding(theme.gap * 0.75)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(theme.palette.textPrimary.color.opacity(isFocused ? 0.12 : 0), in: RoundedRectangle(cornerRadius: theme.sheetRadius))
                .focusable()
                .focused($isFocused)
                .focusEffectDisabled()
                // Or the panel would open further down, at the first line that folds.
                .modifier(OffersFocus())
        }
    }
}
#endif
