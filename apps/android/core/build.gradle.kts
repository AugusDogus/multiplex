plugins {
    alias(libs.plugins.kotlin.jvm)
    alias(libs.plugins.kotlin.serialization)
}

kotlin {
    // JVM 17 bytecode so the app and its JVM unit tests can load :core on a JDK 17 Gradle runtime.
    jvmToolchain(17)
    compilerOptions {
        allWarningsAsErrors.set(true)
    }
}

dependencies {
    api(libs.kotlinx.coroutines.core)
    api(libs.kotlinx.serialization.json)
    api(libs.okhttp)

    testImplementation(libs.junit)
    testImplementation(libs.kotlinx.coroutines.test)
    testImplementation(libs.okhttp.mockwebserver)
}

val conformanceVectors = rootProject.layout.projectDirectory.file("../../spec/conformance/syncplay.vectors.json")
val roomVectors = rootProject.layout.projectDirectory.file("../../spec/conformance/room.vectors.json")
val successionVectors = rootProject.layout.projectDirectory.file("../../spec/conformance/succession.vectors.json")
val standstillVectors = rootProject.layout.projectDirectory.file("../../spec/conformance/standstill.vectors.json")
val preferenceVectors = rootProject.layout.projectDirectory.file("../../spec/conformance/playback-preferences.vectors.json")
val parityContract = rootProject.layout.projectDirectory.file("../../spec/conformance/parity.contract.json")

tasks.test {
    inputs.file(conformanceVectors).withPropertyName("conformanceVectors")
    inputs.file(roomVectors).withPropertyName("roomVectors")
    inputs.file(successionVectors).withPropertyName("successionVectors")
    inputs.file(standstillVectors).withPropertyName("standstillVectors")
    inputs.file(preferenceVectors).withPropertyName("preferenceVectors")
    inputs.file(parityContract).withPropertyName("parityContract")
    systemProperty("multiplex.vectors", conformanceVectors.asFile.absolutePath)
    systemProperty("multiplex.roomVectors", roomVectors.asFile.absolutePath)
    systemProperty("multiplex.successionVectors", successionVectors.asFile.absolutePath)
    systemProperty("multiplex.standstillVectors", standstillVectors.asFile.absolutePath)
    systemProperty("multiplex.preferenceVectors", preferenceVectors.asFile.absolutePath)
    systemProperty("multiplex.parityContract", parityContract.asFile.absolutePath)
}

/**
 * Writes the classpath of the Kotlin Tear host (`src/test/kotlin/gg/multiplex/core/tear`), which
 * `./tear-host` runs for `tear test --host`. The host lives in the test source set: it drives
 * real `:core` code and is never packaged into the app.
 */
tasks.register("tearHostClasspath") {
    val classpath = sourceSets.test.get().runtimeClasspath
    val output = layout.buildDirectory.file("tear-host/classpath.txt")
    inputs.files(classpath)
    outputs.file(output)
    doLast { output.get().asFile.writeText(classpath.files.joinToString(File.pathSeparator)) }
}
