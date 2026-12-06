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

  val deviceName: String
    get() = Build.MODEL ?: "phone"
}
