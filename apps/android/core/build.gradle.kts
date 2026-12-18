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

tasks.test {
    inputs.file(conformanceVectors).withPropertyName("conformanceVectors")
    systemProperty("multiplex.vectors", conformanceVectors.asFile.absolutePath)
}
