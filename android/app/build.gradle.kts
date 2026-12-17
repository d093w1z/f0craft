plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.plugin.compose")
}

android {
    namespace = "f0craft.live"
    compileSdk = 36
    buildToolsVersion = "36.0.0"
    ndkVersion = "28.2.13676358"
    defaultConfig {
        applicationId = "f0craft.live"
        minSdk = 29  // native MIDI
        targetSdk = 36
        // -PappVersion=1.2.3 from the release's tag (.github/workflows/release.yml).
        versionName = providers.gradleProperty("appVersion").getOrElse("0.1.0")
        versionCode = versionName!!.split('.').fold(0) { n, x -> n * 1000 + x.toInt() }
        ndk { abiFilters += "arm64-v8a" }
        externalNativeBuild { cmake { targets += "f0craft_android"; arguments += listOf("-DANDROID_STL=c++_static", "-DCMAKE_BUILD_TYPE=RelWithDebInfo") } }
    }
    externalNativeBuild { cmake { path = file("../../CMakeLists.txt"); version = "3.31.6" } }
    // The key is made once and kept by whoever publishes: docs/RELEASING.md. Without it only debug builds can be installed.
    val key = providers.environmentVariable("F0CRAFT_KEY_FILE").orNull
    if (key != null) signingConfigs.create("release") {
        storeFile = file(key)
        storePassword = System.getenv("F0CRAFT_KEY_PASSWORD")
        keyAlias = "f0craft"
        keyPassword = storePassword
    }
    buildTypes {
        debug { manifestPlaceholders["checks"] = "true" }  // P14's checks can be started over USB
        release { manifestPlaceholders["checks"] = "false"; signingConfig = signingConfigs.findByName("release") }
    }
    buildFeatures { compose = true }
    testOptions { unitTests.isIncludeAndroidResources = true }
    compileOptions { sourceCompatibility = JavaVersion.VERSION_17; targetCompatibility = JavaVersion.VERSION_17 }
}

dependencies {
    // The newest that build with SDK 36.
    implementation(platform("androidx.compose:compose-bom:2026.06.01"))
    implementation("androidx.compose.material3:material3")
    implementation("androidx.activity:activity-compose:1.12.4")
    testImplementation("junit:junit:4.13.2")
    // Draws the screens on the computer: ScreensTest.
    testImplementation("org.robolectric:robolectric:4.16")
    testImplementation(platform("androidx.compose:compose-bom:2026.06.01"))
    testImplementation("androidx.compose.ui:ui-test-junit4")
    debugImplementation("androidx.compose.ui:ui-test-manifest")
    testImplementation("org.json:json:20240303")  // Android has it built in
}
