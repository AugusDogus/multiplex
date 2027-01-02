#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Live TV guide: channels by hour with a now line.
public struct LiveTVView: View {
    let embedded: Bool
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.horizontalSizeClass) private var sizeClass

    public init(embedded: Bool = false) {
        self.embedded = embedded
    }

    public var body: some View {
        if embedded {
            content
        } else {
            NavigationStack {
                content
            }
        }
    }

    private var content: some View {
        Group {
            if app.channels.isEmpty, app.watch.away != nil {
                ScrollView { PageFailure(problem: nil) { app.viewerAsks() } }
            } else if app.channels.isEmpty, !app.isLineupKnown {
                skeleton
            } else if app.channels.isEmpty {
                Text("No Live TV tuner on \(app.server?.name ?? "this server"). Set up a DVR in Plex to watch live channels.")
                    .font(theme.font(.body))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .padding(theme.edgeInset)
            } else {
                TimelineView(.everyMinute) { context in
                    let now = context.date
                    guide(now: now)
                        // The guide starts at the top of the hour, so each new hour needs its own listings.
                        .task(id: EpgGuide.windowStart(containing: now, slotMinutes: Self.hour)) { await app.keepGuideCurrent() }
                }
            }
        }
        .navigationTitle(MediaKind.liveTV.label)
        .refreshable { await app.refreshGuide() }
        .toolbar {
            if !embedded {
                ToolbarItem(placement: .topBarLeading) {
                    MultiplexLogo(size: theme.size(.title))
                        .foregroundStyle(theme.palette.textPrimary.color)
                }
            }
        }
    }

    /// Channels down the side, hours across the top, and a line at the current minute. The channel
    /// column stays put while the hours scroll sideways.
    private func guide(now: Date) -> some View {
        GeometryReader { proxy in
            let grid = grid(in: proxy.size, now: now)
            ScrollView {
                HStack(alignment: .top, spacing: 0) {
                    channelColumn(grid, now: now)
                    ScrollView(.horizontal) { programs(grid, now: now) }
                        .scrollIndicators(.hidden)
                }
                .background(theme.palette.surface1.color)
                .clipShape(RoundedRectangle(cornerRadius: theme.sheetRadius))
                .overlay {
                    RoundedRectangle(cornerRadius: theme.sheetRadius)
                        .strokeBorder(theme.hairlineColor, lineWidth: CGFloat(theme.capabilities.minStrokePx))
                }
                .padding(theme.edgeInset)
            }
        }
    }

    /// The sizes of the guide on a page of `size`.
    private func grid(in size: CGSize, now: Date) -> Grid {
        let start = EpgGuide.windowStart(containing: now, slotMinutes: Self.hour)
        let isNarrow = size.width < size.height
        let hours = AppModel.guideSlots * MultiplexTokens.Primitive.epgSlotMinutes / Self.hour
        // A phone puts the name under the logo; wider screens have room for it beside.
        let isStacked = isNarrow && sizeClass == .compact
        let logoWidth = theme.gap * (isStacked ? 5 : 4.5)
        let channelWidth = logoWidth + theme.gap * (isStacked ? 1 : 7.5)
        let available = size.width - theme.edgeInset * 2 - channelWidth
        return Grid(
            start: start,
            hours: hours,
            // A phone shows an hour and a half at a time; wider screens show the whole window.
            hourWidth: isNarrow ? available / 1.5 : available / CGFloat(hours),
            channelWidth: channelWidth,
            logoWidth: logoWidth,
            isStacked: isStacked,
            rowHeight: isStacked
                ? logoWidth / CGFloat(ChannelLogo.aspect.ratio) + theme.gap * 2.75
                : max(theme.vh(MultiplexTokens.Primitive.epgRowHeightVh), logoWidth / CGFloat(ChannelLogo.aspect.ratio) + theme.gap / 2),
            headerHeight: theme.gap * 2
        )
    }

    /// The guide before anybody knows which channels there are.
    private var skeleton: some View {
        GeometryReader { proxy in
            let grid = grid(in: proxy.size, now: Date())
            VStack(alignment: .leading, spacing: 0) {
                Color.clear.frame(height: grid.headerHeight)
                ForEach(0..<Skeletons.rows(filling: proxy.size.height, rowHeight: grid.rowHeight), id: \.self) { row in
                    HStack(spacing: 0) {
                        let layout = grid.isStacked ? AnyLayout(VStackLayout(spacing: theme.gap / 4)) : AnyLayout(HStackLayout(spacing: theme.gap / 2))
                        layout {
                            SkeletonBlock(width: grid.logoWidth, height: grid.logoWidth / CGFloat(ChannelLogo.aspect.ratio))
                            VStack(alignment: grid.isStacked ? .center : .leading, spacing: 0) {
                                SkeletonLine(font: theme.fineFont, width: grid.logoWidth * 0.8)
                                SkeletonLine(font: theme.fineFont, width: grid.logoWidth * 0.3)
                            }
                            .frame(maxWidth: .infinity, alignment: grid.isStacked ? .center : .leading)
                        }
                        .padding(.horizontal, theme.gap / 2)
                        .frame(width: grid.channelWidth)
                        HStack(spacing: theme.gap / 6) {
                            // Programs of an hour and of half an hour, by turns.
                            SkeletonBlock(width: grid.hourWidth / (row.isMultiple(of: 2) ? 1 : 2) - theme.gap / 6)
                            SkeletonBlock()
                        }
                        .frame(height: grid.rowHeight - theme.gap / 6)
                    }
                    .frame(height: grid.rowHeight)
                }
            }
            .background(theme.palette.surface1.color)
            .clipShape(RoundedRectangle(cornerRadius: theme.sheetRadius))
            .padding(theme.edgeInset)
            .frame(height: proxy.size.height, alignment: .top)
        }
        .modifier(SkeletonLabel())
        .gap()
    }

    private nonisolated static let hour = 60

    private struct Grid {
        let start: Date
        let hours: Int
        let hourWidth: CGFloat
        let channelWidth: CGFloat
        let logoWidth: CGFloat
        /// Whether a channel's name stands under its logo.
        let isStacked: Bool
        let rowHeight: CGFloat
        let headerHeight: CGFloat

        var width: CGFloat { hourWidth * CGFloat(hours) }

        func offset(of date: Date) -> CGFloat {
            CGFloat(date.timeIntervalSince(start) / TimeInterval(LiveTVView.hour * 60)) * hourWidth
        }
    }

    private func channelColumn(_ grid: Grid, now: Date) -> some View {
        VStack(spacing: 0) {
            // Here rather than on the line, where it would cover the hours.
            Text(now, format: .dateTime.hour().minute())
                .font(theme.fineFont.weight(.medium).monospacedDigit())
                .foregroundStyle(theme.palette.onAccent.color)
                .fixedSize()
                .padding(.horizontal, theme.gap / 3)
                .padding(.vertical, theme.gap / 8)
                .background(theme.palette.accent.color, in: RoundedRectangle(cornerRadius: theme.tileRadius / 2))
                .frame(height: grid.headerHeight)
                .accessibilityLabel("Now \(now.formatted(date: .omitted, time: .shortened))")
            ForEach(app.channels) { channel in
                Button { Task { await app.tune(channel) } } label: {
                    let layout = grid.isStacked
                        ? AnyLayout(VStackLayout(spacing: theme.gap / 4))
                        : AnyLayout(HStackLayout(spacing: theme.gap / 2))
                    layout {
                        ChannelLogo(channel: channel, width: grid.logoWidth)
                        VStack(alignment: grid.isStacked ? .center : .leading, spacing: 0) {
                            Text(channel.displayName)
                                .font(theme.fineFont.weight(.medium))
                                .foregroundStyle(theme.palette.textPrimary.color)
                            if let number = channel.vcn, number != channel.displayName {
                                Text(number)
                                    .font(theme.fineFont.monospacedDigit())
                                    .foregroundStyle(theme.palette.textSecondary.color)
                            }
                        }
                        .lineLimit(1)
                        // Under a logo there is a little less room than most names take.
                        .minimumScaleFactor(theme.dynamicTypeSize.isAccessibilitySize ? 0.5 : grid.isStacked ? 0.8 : 1)
                        .frame(maxWidth: .infinity, alignment: grid.isStacked ? .center : .leading)
                    }
                    .padding(.horizontal, theme.gap / 2)
                    .frame(width: grid.channelWidth, height: grid.rowHeight)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel("Tune \(channel.displayName)")
            }
        }
        .frame(width: grid.channelWidth)
        .overlay(alignment: .trailing) {
            theme.hairlineColor.frame(width: CGFloat(theme.capabilities.minStrokePx))
        }
    }

    private func programs(_ grid: Grid, now: Date) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 0) {
                ForEach(0..<grid.hours, id: \.self) { hour in
                    Text(grid.start.addingTimeInterval(TimeInterval(hour * Self.hour * 60)), format: .dateTime.hour().minute())
                        .font(theme.font(.overline).weight(.medium).monospacedDigit())
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .padding(.leading, theme.gap / 2)
                        .frame(width: grid.hourWidth, height: grid.headerHeight, alignment: .leading)
                }
            }
            ForEach(app.channels) { programRow(grid, channel: $0, now: now) }
        }
        .frame(width: grid.width, alignment: .leading)
        .padding(.bottom, theme.gap / 4)
    }

    private func programRow(_ grid: Grid, channel: LiveChannel, now: Date) -> some View {
        let cells = EpgGuide.row(app.guide, channel: channel.id, start: grid.start, slots: grid.hours, slotMinutes: Self.hour)
        return ZStack(alignment: .leading) {
            if cells.isEmpty, app.guide.isEmpty, app.watch.away != nil {
                SkeletonBlock(width: grid.hourWidth, height: grid.rowHeight - theme.gap / 3).padding(.leading, theme.gap / 2).gap()
            } else if cells.isEmpty {
                Text("No programming scheduled")
                    .font(theme.fineFont)
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .padding(.leading, theme.gap / 2)
            }
            ForEach(cells, id: \.airing.id) { cell in
                let shape = RoundedRectangle(cornerRadius: theme.tileRadius)
                let isOn = cell.airing.isOn(at: now)
                let fill = theme.palette.textPrimary.color.opacity(isOn ? 0.18 : 0.08)
                Button { Task { await app.watch(cell.airing) } } label: {
                    let code = cell.airing.item.episodeCode
                    VStack(alignment: .leading, spacing: 0) {
                        VStack(alignment: .leading, spacing: 0) {
                            Text(cell.airing.item.grandparentTitle ?? cell.airing.title)
                                .font(theme.font(.overline).weight(.semibold))
                                .lineLimit(code == nil ? 2 : 1)
                            if let code { Text(code).font(theme.fineFont).lineLimit(1) }
                        }
                        .multilineTextAlignment(.leading)
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .padding(theme.gap / 3)
                        .layoutPriority(1)
                        // The line for now takes what the title leaves, so it never strikes through words.
                        if isOn { nowLine(at: grid.offset(of: now) - cell.startSlot * grid.hourWidth) }
                    }
                    .frame(
                        width: max(0, cell.spanSlots * grid.hourWidth - theme.gap / 6),
                        height: grid.rowHeight - theme.gap / 6,
                        alignment: .topLeading
                    )
                    .background(fill, in: shape)
                    .overlay {
                        if isOn, app.tuning == channel.id {
                            ProgressView().accessibilityLabel("Tuning \(channel.displayName)")
                        }
                    }
                }
                .multiplexTileStyle()
                .offset(x: cell.startSlot * grid.hourWidth)
                .disabled(!isOn)
                .accessibilityLabel("\(cell.airing.title) on \(channel.displayName)\(isOn ? ", on now" : "")")
            }
        }
        .frame(width: grid.width, height: grid.rowHeight, alignment: .leading)
    }

    private func nowLine(at offset: CGFloat) -> some View {
        theme.palette.accent.color
            .frame(width: CGFloat(MultiplexTokens.Primitive.epgNowLineWidthPx))
            .frame(maxHeight: .infinity)
            .offset(x: offset)
            .allowsHitTesting(false)
            .accessibilityHidden(true)
    }
}
#endif
