plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
    id("org.jetbrains.kotlin.plugin.compose")
}

android { namespace = "com.windroid.remote"; compileSdk = 35
    buildFeatures { compose = true }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions { jvmTarget = "17" }
    defaultConfig { applicationId = "com.windroid.remote"; minSdk = 26; targetSdk = 35; versionCode = 1; versionName = "0.3.0" }
    signingConfigs {
        create("release") {
            val ks = rootProject.file("../tls/windroid-release.jks")
            if (ks.exists()) {
                storeFile = ks
                storePassword = System.getenv("WD_KEYSTORE_PASSWORD") ?: "windroid2026"
                keyAlias = System.getenv("WD_KEY_ALIAS") ?: "windroid"
                keyPassword = System.getenv("WD_KEY_PASSWORD") ?: "windroid2026"
            }
        }
    }
    buildTypes {
        getByName("release") {
            isMinifyEnabled = false
            val ks = rootProject.file("../tls/windroid-release.jks")
            signingConfig = if (ks.exists()) signingConfigs.getByName("release") else signingConfigs.getByName("debug")
        }
    }
    lint {
        checkReleaseBuilds = false
    }
}

dependencies {
    implementation(platform("androidx.compose:compose-bom:2024.12.01"))
    implementation("androidx.activity:activity-compose:1.10.0")
    implementation("androidx.compose.material3:material3")
    implementation("androidx.compose.ui:ui")
    implementation("androidx.compose.ui:ui-tooling-preview")
    implementation("io.github.webrtc-sdk:android:150.7871.01")
    implementation("com.squareup.okhttp3:okhttp:4.12.0")
    debugImplementation("androidx.compose.ui:ui-tooling")
    testImplementation("junit:junit:4.13.2")
    testImplementation("org.json:json:20240303")
}
