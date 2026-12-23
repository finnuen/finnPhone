package com.finnuen.finnphone.net

import android.app.NotificationChannel
import android.app.NotificationManager
import android.content.Context
import android.os.Build
import android.os.SystemClock
import androidx.core.app.NotificationCompat
import com.finnuen.finnphone.R

// A moving file as a notification: a progress bar and the file's place in the
// batch, so a transfer that runs while the app is in the background is still
// visible. Updates are throttled - one notification per 64 KB chunk would cost
// more than the transfer itself.
object TransferNotice {
  private const val CHANNEL_ID = "transfer"
  private const val ID = 4
  private const val MIN_INTERVAL_MS = 250L

  private var context: Context? = null
  private var manager: NotificationManager? = null
  private var last = 0L

  fun init(context: Context) {
    this.context = context.applicationContext
    manager = context.getSystemService(NotificationManager::class.java)
    if (Build.VERSION.SDK_INT >= 26) {
      val channel = NotificationChannel(
          CHANNEL_ID, context.getString(R.string.app_name), NotificationManager.IMPORTANCE_LOW)
      channel.description = "Files moving between the phone and the computer"
      manager?.createNotificationChannel(channel)
    }
  }

  fun progress(title: String, text: String, percent: Int, force: Boolean = false) {
    val ctx = context ?: return
    val now = SystemClock.elapsedRealtime()
    if (!force && now - last < MIN_INTERVAL_MS) return
    last = now
    val notification = NotificationCompat.Builder(ctx, CHANNEL_ID)
        .setSmallIcon(R.drawable.ic_notification)
        .setContentTitle(title)
        .setContentText(text)
        .setProgress(100, percent.coerceIn(0, 100), false)
        .setOngoing(true)
        .setOnlyAlertOnce(true)
        .build()
    try {
      manager?.notify(ID, notification)
    } catch (_: Exception) {
    }
  }

  fun clear() {
    try {
      manager?.cancel(ID)
    } catch (_: Exception) {
    }
  }
}
