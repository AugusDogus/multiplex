import Foundation
import Testing
@testable import MultiplexCore

/// Playback rules the iPhone, iPad and Apple TV players share.
@Suite("Playback rules")
struct PlaybackRulesTests {
    @Test func seekingBackFromTheEndLeavesTheVideoPaused() {
        #expect(PlaybackStatus.ended.afterSeek == .paused)
        for status in [PlaybackStatus.idle, .loading, .playing, .paused, .failed("gone")] {
            #expect(status.afterSeek == status)
        }
    }
}
