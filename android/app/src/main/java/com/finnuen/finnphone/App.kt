package com.finnuen.finnphone

import android.app.Application
import com.finnuen.finnphone.data.Settings
import com.finnuen.finnphone.net.FileTransfer

class App : Application() {
  override fun onCreate() {
    super.onCreate()
    Settings.init(this)
    FileTransfer.init(this)
    // A fresh process has no services yet, so anything the file says about them
    // is from a session that died with the last one. Clearing it here is what
    // keeps the buttons from offering to stop something that is not running.
    Settings.mirrorRunning = false
    Settings.tetherRunning = false
  }
}
