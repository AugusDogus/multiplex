plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.compose)
}

/**
 * Compiles `packages/tokens/generated/MultiplexTokens.kt` straight into the app. Only that one
 * generated file is copied into the build directory, so tokens are never hand-edited here.
 */
abstract class SyncMultiplexTokens : DefaultTask() {
    @get:InputFile
    @get:PathSensitive(PathSensitivity.RELATIVE)
    abstract val tokens: RegularFileProperty

    @get:OutputDirectory
    abstract val outputDir: DirectoryProperty

    @TaskAction
    fun sync() {
        val target = outputDir.get().dir("gg/multiplex/tokens").asFile
        target.deleteRecursively()
        target.mkdirs()
        tokens.get().asFile.copyTo(target.resolve("MultiplexTokens.kt"), overwrite = true)
    }
}

val syncMultiplexTokens = tasks.register<SyncMultiplexTokens>("syncMultiplexTokens") {
    tokens.set(rootProject.layout.projectDirectory.file("../../packages/tokens/generated/MultiplexTokens.kt"))
}

base {
    archivesName.set("multiplex")
}

/** Empty means live plex.tv. Set to e.g. "http://10.0.2.2:32401" to target `bun run emulate` from the Android Emulator. */
val emulatorOrigin = providers.gradleProperty("multiplex.emulatorOrigin").getOrElse("")

/** Signs the release build with this computer's debug key, so that it installs over a debug build and keeps its data. */
val signsWithDebugKey = providers.gradleProperty("multiplex.debugKey").isPresent

android {
    namespace = "gg.multiplex.android"
    // Current AndroidX, Compose 1.13, Coil 3.7 and Haze 2.3 AARs require compileSdk 37.1.
    compileSdk {
        version = release(37) { minorApiLevel = 1 }
    }

    defaultConfig {
        applicationId = "gg.multiplex.android"
        minSdk = 26
        targetSdk = 37
        versionCode = 1
        versionName = "2.0.0"
        buildConfigField("String", "MULTIPLEX_EMULATOR_ORIGIN", "\"$emulatorOrigin\"")
    }

    buildTypes {
        release {
            // Drops code and resources nothing uses, which is most of the libraries.
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"))
            if (signsWithDebugKey) signingConfig = signingConfigs.getByName("debug")
        }
    }

    // Only a build for the emulator may talk to it, which it does without HTTPS.
    if (emulatorOrigin.isNotEmpty()) {
        sourceSets.getByName("release") {
            manifest.srcFile("src/debug/AndroidManifest.xml")
            res.directories.add("src/debug/res")
        }
    }

    buildFeatures {
        compose = true
        buildConfig = true
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    testOptions {
        unitTests.isReturnDefaultValues = true
        // The TV focus tests lay real Compose trees out on the JVM.
        unitTests.isIncludeAndroidResources = true
        unitTests.all { test ->
            test.maxParallelForks = 4
            val contract = rootProject.layout.projectDirectory.file("../../spec/conformance/parity.contract.json")
            test.inputs.file(contract).withPropertyName("parityContract")
            // The parity sweep also reads the app's own sources for banned copy.
            test.inputs.dir(layout.projectDirectory.dir("src/main")).withPropertyName("appSources")
            test.systemProperty("multiplex.parityContract", contract.asFile.absolutePath)
            test.systemProperty("multiplex.appSources", layout.projectDirectory.dir("src/main").asFile.absolutePath)
        }
    }
}

androidComponents {
    onVariants { variant ->
        variant.sources.kotlin?.addGeneratedSourceDirectory(syncMultiplexTokens, SyncMultiplexTokens::outputDir)
    }
}

// Strong Skipping Mode is always on with the Kotlin 2.4 Compose compiler; the opt-in flag is a
// deprecation error there, so it is intentionally not declared.
composeCompiler {
    includeSourceInformation.set(true)
}

dependencies {
    implementation(project(":core"))

    implementation(platform(libs.compose.bom))
    implementation(libs.compose.ui)
    implementation(libs.compose.foundation)
    implementation(libs.compose.material3)
    implementation(libs.tv.material)
    implementation(libs.compose.material.icons.extended)
    implementation(libs.activity.compose)
    implementation(libs.browser)
    implementation(libs.lifecycle.runtime.compose)
    implementation(libs.kotlinx.coroutines.android)

    implementation(libs.media3.exoplayer)
    implementation(libs.media3.exoplayer.hls)
    implementation(libs.media3.session)
    implementation(libs.media3.ui.compose)

    implementation(libs.haze)
    implementation(libs.haze.blur)

    implementation(libs.coil.compose)
    implementation(libs.coil.network.okhttp)

    testImplementation(platform(libs.compose.bom))
    testImplementation(libs.compose.ui.test.junit4)
    debugImplementation(libs.compose.ui.test.manifest)
    testImplementation(libs.robolectric)
    testImplementation(libs.junit)
    testImplementation(libs.kotlinx.coroutines.test)
    testImplementation(libs.okhttp.mockwebserver)
}
