#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import SwiftUI

/// Everything a member of a cast is in on this server. The shelves say whose they are, since the
/// title block follows the focus.
struct TVPersonPage: View {
    let person: Person
    @State private var found = Loadable<Appearances>.loading
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        TVShelfPage(resting: TVSpotlight(title: person.name), isLoading: found.isLoading) {
            switch found {
            case .loading:
                TVSkeletonShelves()
            case let .failed(problem):
                LoadFailure(problem: problem) { Task { found = await app.appearances(of: person) } } shapes: { TVSkeletonShelves() }
            case let .loaded(found) where found.rows.isEmpty:
                // Focusable so that focus stays on the page and Back still works from it.
                Text(person.nothing(on: app.server?.name))
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .focusable()
                    .focusEffectDisabled()
                    .padding(.leading, TVFrame.inset)
            case let .loaded(found):
                ForEach(found.rows) { row in
                    TVShelf("\(row.title) with \(person.name)", items: row.items) { TVItemTile(item: $0) }
                }
            }
        }
        .task(id: app.readings) {
            for source in AppModel.Source.order(isEmpty: found.value == nil) {
                let next = await app.appearances(of: person, from: source)
                if found.value == nil || next.value != nil { found = next }
            }
        }
    }
}
#endif
