plugins {
  alias(libs.plugins.android.application)
  alias(libs.plugins.kotlin.compose)
}

// The version lives in ../VERSION and nowhere else. versionCode follows it, so
// an update always installs over the previous copy.
val appVersion: String = rootProject.file("../VERSION").readText().trim()
fun versionPart(index: Int): Int =
    appVersion.split(".").getOrNull(index)?.toIntOrNull() ?: 0
val appVersionCode: Int = versionPart(0) * 10000 + versionPart(1) * 100

android {
  namespace = "com.finnuen.finnphone"
  compileSdk { version = release(36) { minorApiLevel = 1 } }

  defaultConfig {
    applicationId = "com.finnuen.finnphone"
    // 29 because the tunnel library (hev-socks5-tunnel) is built for it, and
    // because the mediaProjection foreground service type starts there anyway.
    minSdk = 29
    targetSdk = 36
    versionCode = appVersionCode
    versionName = appVersion
  }

  buildTypes {
    release {
      isMinifyEnabled = false
      proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
      // Sideloaded like the other finnuen apps. No upload keystore lives in the
      // repository, so the build signs with the debug key; an update installs
      // over the previous copy as long as both were signed here.
      signingConfig = signingConfigs.getByName("debug")
    }
  }

  compileOptions {
    sourceCompatibility = JavaVersion.VERSION_11
    targetCompatibility = JavaVersion.VERSION_11
  }

  buildFeatures {
    compose = true
    buildConfig = true
  }

  testOptions {
    unitTests { isIncludeAndroidResources = true }
  }

  dependenciesInfo {
    includeInApk = false
    includeInBundle = true
  }
}

dependencies {
  implementation(libs.androidx.core.ktx)
  implementation(libs.androidx.activity.compose)
  implementation(libs.androidx.lifecycle.runtime.ktx)
  implementation(libs.androidx.lifecycle.runtime.compose)
  implementation(platform(libs.androidx.compose.bom))
  implementation(libs.androidx.compose.ui)
  implementation(libs.androidx.compose.ui.graphics)
  implementation(libs.androidx.compose.ui.tooling.preview)
  implementation(libs.androidx.compose.material3)
  implementation(libs.kotlinx.coroutines.android)

  // hev-socks5-tunnel 2.20.0, MIT: the userspace TCP/UDP stack that turns the
  // VPN's tun device into SOCKS5 traffic. Vendored so the build needs no NDK.
  implementation(files("libs/hev-socks5-tunnel.aar"))

  testImplementation(libs.junit)
}
