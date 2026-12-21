package com.finnuen.finnphone.data

import android.content.Context
import android.content.SharedPreferences
import android.os.Build

// One file, one place: everything the app remembers between launches.
object Settings {
  private var prefs: SharedPreferences? = null

  fun init(context: Context) {
    if (prefs == null) {
      prefs = context.applicationContext
          .getSharedPreferences("finnphone", Context.MODE_PRIVATE)
    }
  }

  private fun p(): SharedPreferences? = prefs

  var token: String
    get() = p()?.getString("token", "") ?: ""
    set(value) {
      p()?.edit()?.putString("token", value)?.apply()
    }

  var lastHost: String
    get() = p()?.getString("lastHost", "") ?: ""
    set(value) {
      p()?.edit()?.putString("lastHost", value)?.apply()
    }

  var lastPort: Int
    get() = p()?.getInt("lastPort", 5321) ?: 5321
    set(value) {
      p()?.edit()?.putInt("lastPort", value)?.apply()
    }

  var fitToScreen: Boolean
    get() = p()?.getBoolean("fit", true) ?: true
    set(value) {
      p()?.edit()?.putBoolean("fit", value)?.apply()
    }

  // Written by the services, read by the screen. A service can outlive the
  // activity, and a flow in a companion object was not reaching the UI, so the
  // truth lives in one file both sides read.
  var tetherRunning: Boolean
    get() = p()?.getBoolean("tether_running", false) ?: false
    set(value) {
      p()?.edit()?.putBoolean("tether_running", value)?.apply()
    }

  var mirrorRunning: Boolean
    get() = p()?.getBoolean("mirror_running", false) ?: false
    set(value) {
      p()?.edit()?.putBoolean("mirror_running", value)?.apply()
    }

  var cameraRunning: Boolean
    get() = p()?.getBoolean("camera_running", false) ?: false
    set(value) {
      p()?.edit()?.putBoolean("camera_running", value)?.apply()
    }

  // CameraCharacteristics.LENS_FACING_BACK is 0 and LENS_FACING_FRONT is 1.
  // Remembered so the next camera session opens the lens last used.
  var cameraFacing: Int
    get() = p()?.getInt("camera_facing", 0) ?: 0
    set(value) {
      p()?.edit()?.putInt("camera_facing", value)?.apply()
    }

  // Quarter turns the user added to the camera picture, and the crop chosen
  // from the four presets. Kept so a mount that stays sideways stays fixed.
  var cameraRotation: Int
    get() = p()?.getInt("camera_rotation", 0) ?: 0
    set(value) {
      p()?.edit()?.putInt("camera_rotation", value % 4)?.apply()
    }

  var cameraCrop: Int
    get() = p()?.getInt("camera_crop", 0) ?: 0
    set(value) {
      p()?.edit()?.putInt("camera_crop", value)?.apply()
    }

  val deviceName: String
    get() = Build.MODEL ?: "phone"
}
