#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Live TV: channels down the side, half hours across, a line at the current time, and the focused
/// program in the title block.
struct TVGuideView: View {
    /// The time being browsed. Moving up or down stays at it, however long the programs there are.
    @State private var cursor = Date.distantPast
    @State private var hasOpened = false
    @FocusState private var focused: Cell?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    private static let slotMinutes = MultiplexTokens.Primitive.epgSlotMinutes
    /// Three hours: names of programs need the room that a day at a glance would take.
    private static let slots = 6
    private static let logoWidth = TVFrame.inset
    private static let channelWidth = TVFrame.inset * 2.5
    private static let headerHeight = TVFrame.tabHeight
    private static let rowHeight = TVFrame.menuItem + TVFrame.gap * 0.75
    private static let spacing = TVFrame.gap / 4
    private static let programsLeft = TVFrame.inset + channelWidth + spacing
    private static let slotWidth = (TVFrame.screenWidth - programsLeft - TVFrame.safe) / CGFloat(slots)
    private static let guideTop = TVFrame.shelfTop - TVFrame.gap * 2

    /// A place in the guide; `airing` is `nil` on a channel without listings.
    private struct Cell: Hashable {
        let channel: LiveChannel.ID
        let airing: EpgAiring.ID?
    }

    var body: some View {
        TimelineView(.everyMinute) { context in
            let now = context.date
            let start = EpgGuide.windowStart(containing: now, slotMinutes: 60)
            TVPage(resting: resting) { spotlight in
                if isAway {
                    PageFailure(problem: nil) { app.viewerAsks() }
                } else if let spotlight {
                    TVTitleBlock(spotlight: spotlight)
                        .padding(.leading, TVFrame.inset)
                        .padding(.top, TVFrame.inset)
                }
                if !app.channels.isEmpty {
                    guide(start: start, now: now).offset(y: Self.guideTop)
                } else if isWaiting, !isAway {
                    skeleton.offset(y: Self.guideTop)
                }
            }
            // The guide starts at the top of the hour, so each new hour needs its own listings.
            .task(id: start) { await app.keepGuideCurrent() }
            // The guide opens on what the first channel has on, not on what began the hour.
            .task(id: app.channels.first?.id) {
                guard let channel = app.channels.first else { return }
                while app.guide.isEmpty, !Task.isCancelled { try? await Task.sleep(for: .milliseconds(100)) }
                let airing = EpgGuide.airing(on: channel.id, at: Date(), in: app.guide)
                if !hasOpened, let airing { focused = Cell(channel: channel.id, airing: airing.id) }
                hasOpened = true
            }
            .onChange(of: focused) { previous, now in
                guard let now, now.channel == previous?.channel, let airing = app.guide.first(where: { $0.id == now.airing }) else { return }
                cursor = airing.beginsAt
            }
        }
    }

    /// Nobody can say which channels a server has that is away.
    private var isWaiting: Bool { app.channels.isEmpty && (!app.isLineupKnown || app.watch.away != nil) }

    private var isAway: Bool { app.channels.isEmpty && app.watch.away != nil }

    private var resting: TVSpotlight {
        app.channels.isEmpty && !isWaiting
            ? TVSpotlight(
                title: MediaKind.liveTV.label,
                summary: "\(app.server?.name ?? "This server") has no Live TV this account can watch. Set up a tuner in Plex, or ask the server's owner to share Live TV with you."
            )
            : TVSpotlight(title: MediaKind.liveTV.label, facts: [app.server?.name].compactMap { $0 })
    }

    private func guide(start: Date, now: Date) -> some View {
        let height = TVFrame.screenHeight - Self.guideTop
        return VStack(alignment: .leading, spacing: 0) {
            header(start)
            ScrollView {
                LazyVStack(alignment: .leading, spacing: Self.spacing) {
                    ForEach(app.channels) { row($0, start: start, now: now) }
                }
                .padding(.top, Self.spacing)
                .padding(.bottom, TVFrame.safe)
            }
            .scrollIndicators(.hidden)
            .focusSection()
        }
        .frame(width: TVFrame.screenWidth, height: height, alignment: .topLeading)
    }

    /// Channels and what is on, before anybody knows which there are.
    private var skeleton: some View {
        let height = TVFrame.screenHeight - Self.guideTop
        return VStack(alignment: .leading, spacing: Self.spacing) {
            Color.clear.frame(height: Self.headerHeight)
            ForEach(0..<Skeletons.rows(filling: height, rowHeight: Self.rowHeight + Self.spacing), id: \.self) { row in
                HStack(spacing: Self.spacing) {
                    HStack(spacing: theme.gap / 2) {
                        SkeletonBlock(width: Self.logoWidth, height: Self.logoWidth / CGFloat(ChannelLogo.aspect.ratio))
                        SkeletonLine(font: theme.font(.overline), width: Self.logoWidth * 0.8)
                    }
                    .frame(width: Self.channelWidth, height: Self.rowHeight, alignment: .leading)
                    // Programs of an hour and of two, by turns.
                    SkeletonBlock(width: Self.slotWidth * CGFloat(row.isMultiple(of: 2) ? 2 : 4) - Self.spacing, height: Self.rowHeight)
                    SkeletonBlock(height: Self.rowHeight)
                }
            }
        }
        .padding(.leading, TVFrame.inset)
        .padding(.trailing, TVFrame.safe + Self.spacing)
        .frame(width: TVFrame.screenWidth, height: height, alignment: .topLeading)
        .clipped()
        .modifier(HoldsFocus())
        .modifier(SkeletonLabel())
        .gap()
    }

    private func header(_ start: Date) -> some View {
        HStack(spacing: 0) {
            Text("Today")
                .foregroundStyle(theme.palette.textSecondary.color)
                .frame(width: Self.programsLeft - TVFrame.inset, alignment: .leading)
            ForEach(0..<Self.slots, id: \.self) { slot in
                Text(start.addingTimeInterval(TimeInterval(slot * Self.slotMinutes * 60)), format: .dateTime.hour().minute())
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .frame(width: Self.slotWidth, alignment: .leading)
            }
        }
        .font(theme.font(.overline).weight(.semibold).monospacedDigit())
        .frame(height: Self.headerHeight)
        .padding(.leading, TVFrame.inset)
    }

    private func row(_ channel: LiveChannel, start: Date, now: Date) -> some View {
        // The last minutes of a program that ended leave a sliver too thin to read or press.
        let cells = EpgGuide.row(app.guide, channel: channel.id, start: start, slots: Self.slots, slotMinutes: Self.slotMinutes)
            .filter { $0.spanSlots * Self.slotWidth >= TVFrame.gap }
        let isTuning = app.tuning == channel.id
        let time = max(cursor, now)
        let line = CGFloat(now.timeIntervalSince(start) / TimeInterval(Self.slotMinutes * 60)) * Self.slotWidth - theme.gap / 2
        let entry = cells.first { $0.airing.endsAt > time } ?? cells.last
        return HStack(spacing: Self.spacing) {
            HStack(spacing: theme.gap / 2) {
                ChannelLogo(channel: channel, width: Self.logoWidth)
                VStack(alignment: .leading, spacing: 0) {
                    Text(channel.displayName)
                        .font(theme.font(.overline).weight(.semibold))
                        .foregroundStyle(theme.palette.textPrimary.color)
                    if let number = channel.vcn, number != channel.displayName {
                        Text(number)
                            .font(theme.fineFont.monospacedDigit())
                            .foregroundStyle(theme.palette.textSecondary.color)
                    }
                }
                .lineLimit(1)
            }
            .frame(width: Self.channelWidth, height: Self.rowHeight, alignment: .leading)
            .accessibilityElement(children: .combine)
            ZStack(alignment: .leading) {
                if cells.isEmpty {
                    // Some channels list nothing; they can still be watched.
                    let isMissing = app.guide.isEmpty && app.watch.away != nil
                    Button { Task { await app.tune(channel) } } label: {
                        TVProgramLabel(title: isMissing ? "Not here yet" : "No listings", detail: "Watch \(channel.displayName)", isTuning: isTuning, now: line)
                    }
                    .gap(isMissing)
                    .buttonStyle(TVProgramStyle(isOn: true, spotlight: TVSpotlight(title: channel.displayName, facts: [channel.vcn].compactMap { $0 })))
                    .focused($focused, equals: Cell(channel: channel.id, airing: nil))
                }
                ForEach(cells, id: \.airing.id) { cell in
                    let isOn = cell.airing.isOn(at: now)
                    Button { choose(cell.airing, on: channel, isOn: isOn) } label: {
                        TVProgramLabel(
                            title: cell.airing.item.grandparentTitle ?? cell.airing.title,
                            detail: cell.airing.timing(at: now),
                            isTuning: isTuning && isOn,
                            now: isOn ? line - cell.startSlot * Self.slotWidth : nil
                        )
                    }
                    .buttonStyle(TVProgramStyle(isOn: isOn, spotlight: app.spotlight(for: cell.airing, at: now)))
                    .focused($focused, equals: Cell(channel: channel.id, airing: cell.airing.id))
                    .frame(width: max(0, cell.spanSlots * Self.slotWidth - Self.spacing))
                    .offset(x: cell.startSlot * Self.slotWidth)
                    .accessibilityLabel("\(cell.airing.title) on \(channel.displayName), \(cell.airing.timing(at: now))")
                    .accessibilityValue(isTuning && isOn ? "Tuning" : "")
                }
            }
            .frame(width: Self.slotWidth * CGFloat(Self.slots), height: Self.rowHeight, alignment: .leading)
        }
        .padding(.leading, TVFrame.inset)
        .focusSection()
        .defaultFocus($focused, Cell(channel: channel.id, airing: entry?.airing.id), priority: .userInitiated)
    }

    private func choose(_ airing: EpgAiring, on channel: LiveChannel, isOn: Bool) {
        guard isOn else {
            let times = airing.timing(at: Date())
            return app.presentNotice(
                airing.endsAt <= Date()
                    ? "\(airing.title) is over. It was on \(channel.displayName) from \(times)."
                    : "\(airing.title) has not started. It is on \(channel.displayName) from \(times)."
            )
        }
        Task { await app.watch(airing) }
    }
}

/// A program's name and time. While it is on, the line that marks now passes behind them rather than through.
private struct TVProgramLabel: View {
    let title: String
    let detail: String
    let isTuning: Bool
    /// Where now falls, from the label's leading edge.
    let now: CGFloat?
    @State private var words = CGRect.zero
    @Environment(\.multiplexTheme) private var theme
    private nonisolated static let space = "program"

    var body: some View {
        HStack(spacing: theme.gap / 3) {
            // A short program gives its second line to its name. The title block has its time.
            ViewThatFits(in: .horizontal) {
                VStack(alignment: .leading, spacing: 0) {
                    Text(title).font(theme.font(.overline).weight(.semibold))
                    Text(detail).font(theme.fineFont).opacity(0.7)
                }
                .lineLimit(1)
                Text(title).font(theme.font(.overline).weight(.semibold)).lineLimit(2)
            }
            .multilineTextAlignment(.leading)
            .onGeometryChange(for: CGRect.self) { $0.frame(in: .named(Self.space)) } action: { words = $0 }
            Spacer(minLength: 0)
            if isTuning { ProgressView() }
        }
        .frame(maxHeight: .infinity)
        .coordinateSpace(.named(Self.space))
        .background(alignment: .topLeading) {
            if let now {
                let width = CGFloat(MultiplexTokens.Primitive.epgNowLineWidthPx)
                let crosses = now + width >= words.minX && now <= words.maxX
                VStack(spacing: crosses ? words.height : 0) {
                    theme.palette.live.color
                    theme.palette.live.color
                }
                .frame(width: width)
                .offset(x: now)
                .accessibilityHidden(true)
            }
        }
    }
}

private struct TVProgramStyle: ButtonStyle {
    let isOn: Bool
    let spotlight: TVSpotlight

    func makeBody(configuration: Configuration) -> some View { Look(configuration: configuration, isOn: isOn, spotlight: spotlight) }

    private struct Look: View {
        let configuration: Configuration
        let isOn: Bool
        let spotlight: TVSpotlight
        @Environment(\.isFocused) private var isFocused
        @Environment(\.multiplexTheme) private var theme

        var body: some View {
            configuration.label
                .foregroundStyle(isFocused ? theme.palette.onAccent.color : theme.palette.textPrimary.color)
                .padding(.horizontal, theme.gap / 2)
                .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .leading)
                .background(
                    isFocused ? theme.palette.accent.color : theme.palette.textPrimary.color.opacity(isOn ? 0.18 : 0.08),
                    in: RoundedRectangle(cornerRadius: theme.tileRadius)
                )
                .clipShape(RoundedRectangle(cornerRadius: theme.tileRadius))
                .modifier(TakesStage(spotlight: spotlight))
        }
    }
}
#endif
