// swift-tools-version: 6.2
import Foundation
import PackageDescription

// Opt-in libmpv backend (Metal + VideoToolbox + libass). Off by default so `swift test` on
// Linux never resolves MPVKit's Apple-only binary xcframeworks.
let enableMPV = ProcessInfo.processInfo.environment["MULTIPLEX_MPV"] == "1"

var mediaDependencies: [Target.Dependency] = ["MultiplexCore"]
var packageDependencies: [Package.Dependency] = [
    .package(url: "https://github.com/anomalyco/tear", from: "0.4.0"),
]
if enableMPV {
    packageDependencies.append(.package(url: "https://github.com/mpvkit/MPVKit.git", from: "0.40.0"))
    mediaDependencies.append(.product(name: "MPVKit", package: "MPVKit"))
}

let package = Package(
    name: "Multiplex",
    platforms: [.iOS(.v26), .tvOS(.v26), .macOS(.v26)],
    products: [
        .library(name: "MultiplexCore", targets: ["MultiplexCore"]),
        .library(name: "MultiplexDesignTokens", targets: ["MultiplexDesignTokens"]),
        .library(name: "MultiplexDesign", targets: ["MultiplexDesign"]),
        .library(name: "MultiplexMedia", targets: ["MultiplexMedia"]),
        .library(name: "MultiplexFeatures", targets: ["MultiplexFeatures"]),
        // xtool builds an app bundle from a library product whose target owns `@main`.
        .library(name: "MultiplexApp", targets: ["MultiplexApp"]),
        .library(name: "MultiplexTV", targets: ["MultiplexTV"]),
        .executable(name: "MultiplexTearHost", targets: ["MultiplexTearHost"]),
    ],
    dependencies: packageDependencies,
    targets: [
        // Symlink to packages/tokens/generated/MultiplexTokens.swift. The module is not named
        // `MultiplexTokens` because that would shadow the generated `MultiplexTokens` enum,
        // and its `Glass` gate collides with SwiftUI's `Glass`, so callers must qualify it.
        .target(name: "MultiplexDesignTokens"),
        .target(name: "MultiplexCore"),
        .target(name: "MultiplexDesign", dependencies: ["MultiplexCore", "MultiplexDesignTokens"]),
        .target(name: "MultiplexMedia", dependencies: mediaDependencies),
        .target(
            name: "MultiplexFeatures",
            dependencies: ["MultiplexCore", "MultiplexDesign", "MultiplexDesignTokens", "MultiplexMedia"]
        ),
        .target(name: "MultiplexApp", dependencies: ["MultiplexFeatures"]),
        .target(name: "MultiplexTV", dependencies: ["MultiplexFeatures"]),
        .executableTarget(
            name: "MultiplexTearHost",
            dependencies: [
                "MultiplexCore",
                .product(name: "TearHost", package: "tear"),
            ]
        ),
        .testTarget(
            name: "MultiplexCoreTests",
            dependencies: [
                "MultiplexCore",
                .product(name: "TearPBT", package: "tear"),
                .product(name: "TearPBTSwiftTesting", package: "tear"),
            ]
        ),
    ],
    swiftLanguageModes: [.v6]
)
