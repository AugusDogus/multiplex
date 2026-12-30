import Foundation

/// What a subtitle costs that the server has to draw into the picture.
public enum SubtitleLoss {
    /// In the words every Multiplex app uses; `nil` when nothing is lost that this device would have
    /// had. The server encodes the video without HDR. It keeps surround sound for an Apple TV, and AAC
    /// as it is everywhere. Any other sound becomes stereo.
    public static func note(video: MediaStream?, audio: MediaStream?, playsHDR: Bool, platform: String) -> String? {
        var lost: [String] = []
        if playsHDR, video?.isHDR == true { lost.append("HDR") }
        if platform != "tvOS", (audio?.channels ?? 0) > 2, audio?.codec?.lowercased() != "aac" { lost.append("surround sound") }
        return lost.isEmpty ? nil : "Your server draws these into the picture, so you lose \(lost.joined(separator: " and "))."
    }
}
