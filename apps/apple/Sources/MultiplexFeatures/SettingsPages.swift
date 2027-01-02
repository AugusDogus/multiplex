#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// The version of the running app.
enum AppVersion {
    static var label: String {
        let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String
        return version.map { "Version \($0)" } ?? "Development version"
    }
}

#if os(iOS)
/// Settings in a sheet of their own, whose pages open inside it.
struct SettingsSheet<Page: View>: View {
    @ViewBuilder let page: () -> Page
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            page().toolbar {
                ToolbarItem(placement: .confirmationAction) {
                    Button("Done") { dismiss() }
                }
            }
        }
        .tint(theme.palette.textPrimary.color)
        // Not the height of the drawer it takes over from.
        .presentationSizing(.form)
        .presentationBackground(theme.palette.canvas.color)
        .presentationDragIndicator(.visible)
    }
}

/// How the app plays, what it is, and the pages Plex itself has for the account.
struct SettingsView: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        SettingsPage(note: nil) {
            SettingsCard {
                NavigationLink { PlaybackSettingsView() } label: { SettingRow(title: AppleScreenCopy.playback, symbol: "chevron.right") }
                SettingDivider()
                NavigationLink { AboutView() } label: { SettingRow(title: AppleScreenCopy.about, symbol: "chevron.right") }
            }
            .multiplexPressStyle()
            VStack(alignment: .leading, spacing: theme.gap / 2) {
                Text("Plex")
                    .font(theme.font(.caption).weight(.semibold))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .padding(.horizontal, theme.gap * 0.8)
                    .accessibilityAddTraits(.isHeader)
                SettingsCard {
                    if let user = app.session?.user {
                        if let email = user.email, !email.isEmpty {
                            SettingRow(title: "Email", detail: email).textSelection(.enabled)
                            SettingDivider()
                        }
                        link("Plex Pass", user.plexPassLabel == "Plex Pass" ? nil : user.plexPassLabel, PlexAccountPage.plexPass(for: user))
                        SettingDivider()
                    }
                    link("Plex Account", nil, PlexAccountPage.account)
                    SettingDivider()
                    link("Plex Billing", nil, PlexAccountPage.billing)
                }
                .multiplexPressStyle()
            }
        }
        .navigationTitle(AppleScreenCopy.settings)
    }

    private func link(_ title: String, _ detail: String?, _ url: URL) -> some View {
        Link(destination: url) { SettingRow(title: title, detail: detail, symbol: "arrow.up.right") }
            .accessibilityHint("Opens plex.tv")
    }
}

/// What every video starts with.
private struct PlaybackSettingsView: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        @Bindable var player = app.player
        SettingsPage(note: PlaybackSetting.note) {
            SettingsCard {
                ForEach(PlaybackSetting.allCases) { setting in
                    NavigationLink {
                        PlaybackChoicesView(setting: setting)
                    } label: {
                        SettingRow(title: setting.rawValue, detail: setting.value(in: player.defaults), symbol: "chevron.right")
                    }
                    .multiplexPressStyle()
                    SettingDivider()
                }
                Toggle(isOn: $player.autoPlaysNextEpisode) {
                    SettingLabel(title: "Auto Play", detail: PlaybackSetting.autoPlayDetail)
                }
                .tint(theme.palette.syncActive.color)
                .padding(theme.gap * 0.8)
            }
        }
        .navigationTitle(AppleScreenCopy.playback)
    }
}

/// What one of them can be set to.
private struct PlaybackChoicesView: View {
    let setting: PlaybackSetting
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        let choices = setting.choices(from: app.player.defaults)
        SettingsPage(note: setting.detail) {
            SettingsCard {
                ForEach(choices) { choice in
                    Button {
                        app.player.defaults = choice.result
                        dismiss()
                    } label: {
                        HStack {
                            Text(choice.label).font(theme.font(.caption))
                            Spacer(minLength: theme.gap)
                            if choice.isSelected { Image(systemName: "checkmark").font(theme.font(.caption).weight(.semibold)) }
                        }
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .padding(theme.gap * 0.8)
                        .contentShape(Rectangle())
                    }
                    .multiplexPressStyle()
                    .accessibilityAddTraits(choice.isSelected ? .isSelected : [])
                    if choice.id != choices.last?.id { SettingDivider() }
                }
            }
        }
        .navigationTitle(setting.rawValue)
    }
}

/// What this app is, whose it is not, and where it comes from.
private struct AboutView: View {
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        SettingsPage(note: nil) {
            SettingsCard {
                VStack(alignment: .leading, spacing: theme.gap / 2) {
                    MultiplexLogo(size: theme.size(.display))
                    Text("Multiplex").font(theme.font(.title))
                    Text(AppVersion.label)
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.textSecondary.color)
                    Text(AppleScreenCopy.notAffiliated).font(theme.font(.caption))
                }
                .foregroundStyle(theme.palette.textPrimary.color)
                .padding(theme.gap * 0.8)
            }
            SettingsCard {
                link("Source Code", AppleScreenCopy.sourceAddress, URL(string: "https://\(AppleScreenCopy.sourceAddress)"))
                SettingDivider()
                link("Plex's Terms of Service", "plex.tv", PlexAccountPage.terms)
                SettingDivider()
                link("Plex's Privacy Policy", "plex.tv", PlexAccountPage.privacy)
            }
        }
        .navigationTitle(AppleScreenCopy.about)
    }

    @ViewBuilder private func link(_ title: String, _ detail: String, _ url: URL?) -> some View {
        if let url {
            Link(destination: url) { SettingRow(title: title, detail: detail, symbol: "arrow.up.right") }
                .multiplexPressStyle()
        }
    }
}

private struct SettingLabel: View {
    let title: String
    var detail: String? = nil
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(title)
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.textPrimary.color)
            if let detail {
                Text(detail)
                    .font(theme.font(.overline))
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
        }
    }
}

private struct SettingRow: View {
    let title: String
    var detail: String? = nil
    /// `nil` for a row that only says something.
    var symbol: String? = nil
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        HStack(spacing: theme.gap) {
            SettingLabel(title: title, detail: detail)
            Spacer(minLength: 0)
            if let symbol {
                Image(systemName: symbol)
                    .font(theme.font(.overline))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .accessibilityHidden(true)
            }
        }
        .multilineTextAlignment(.leading)
        .padding(theme.gap * 0.8)
        .contentShape(Rectangle())
    }
}

struct SettingDivider: View {
    @Environment(\.multiplexTheme) private var theme

    var body: some View { Divider().padding(.leading, theme.gap * 0.8) }
}

/// Rows that belong together.
struct SettingsCard<Content: View>: View {
    /// What sets it off from the ground it is on.
    var fill: Color?
    @ViewBuilder let content: () -> Content
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: 0) { content() }
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(fill ?? theme.palette.surface2.color, in: RoundedRectangle(cornerRadius: theme.sheetRadius))
    }
}

/// A page of cards, with `note` under them. An iPad keeps the rows short enough to read across.
private struct SettingsPage<Content: View>: View {
    let note: String?
    @ViewBuilder let content: () -> Content
    @Environment(\.multiplexTheme) private var theme

    private static var maxWidth: CGFloat { 640 }

    var body: some View {
        ScrollView { rows }
        .contentMargins(.vertical, theme.gap / 2, for: .scrollContent)
        .navigationBarTitleDisplayMode(.inline)
        // The system's own behind a page that is opened from another has the color of the cards.
        .containerBackground(theme.palette.canvas.color, for: .navigation)
    }

    private var rows: some View {
        VStack(alignment: .leading, spacing: theme.gap) {
            content()
            if let note {
                Text(note)
                    .font(theme.font(.overline))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .padding(.horizontal, theme.gap * 0.8)
            }
        }
        .frame(maxWidth: Self.maxWidth)
        .frame(maxWidth: .infinity)
        .padding(.horizontal, theme.edgeInset)
    }
}
#else
/// What every video starts with, as a side panel.
struct TVPlaybackPanel: View {
    @State private var open: PlaybackSetting?
    @Environment(AppModel.self) private var app

    var body: some View {
        let player = app.player
        if let open {
            TVPanel(title: open.rawValue, detail: open.detail) {
                ForEach(open.choices(from: player.defaults)) { choice in
                    TVPanelRow(title: choice.label, isSelected: choice.isSelected) {
                        player.defaults = choice.result
                        self.open = nil
                    }
                }
            }
            .onExitCommand { self.open = nil }
        } else {
            TVPanel(title: AppleScreenCopy.playback, detail: PlaybackSetting.note) {
                ForEach(PlaybackSetting.allCases) { setting in
                    TVPanelRow(title: setting.rawValue, detail: setting.value(in: player.defaults)) { open = setting }
                }
                TVPanelRow(title: "Auto Play", detail: player.autoPlaysNextEpisode ? "On" : "Off") { player.autoPlaysNextEpisode.toggle() }
            }
        }
    }
}

/// The version, whose app this is not, and where it comes from. There is no browser to open a link in.
struct TVAboutPanel: View {
    @Environment(\.dismiss) private var dismiss
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        TVPanel(title: AppleScreenCopy.about, detail: AppVersion.label) {
            VStack(alignment: .leading, spacing: theme.gap / 2) {
                Text(AppleScreenCopy.notAffiliated)
                Text("The source code is at \(AppleScreenCopy.sourceAddress).")
            }
            .font(theme.font(.caption))
            .foregroundStyle(theme.palette.textPrimary.color)
            .padding(theme.gap * 0.75)
            TVPanelRow(title: "Done") { dismiss() }
        }
    }
}
#endif
#endif
