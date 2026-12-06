package com.finnuen.finnphone

import android.app.Application
import com.finnuen.finnphone.data.Settings

class App : Application() {
  override fun onCreate() {
    super.onCreate()
    Settings.init(this)
  }
}
