package com.finnuen.finnphone.service

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import androidx.core.app.NotificationCompat
import androidx.core.app.ServiceCompat
import androidx.core.content.ContextCompat
import com.finnuen.finnphone.MainActivity
import com.finnuen.finnphone.R
import com.finnuen.finnphone.net.Link
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch

// Keeps the connection - and with it transfers and running captures - alive
// while the app is in the background, and says so in the notification shade.
// Without a foreground service Android is free to kill the process as soon as
// the task leaves the screen, and the connection dies with it.
class LinkService : Service() {
  companion object {
    private const val CHANNEL_ID = "link"
    private const val NOTIFICATION_ID = 3

    const val ACTION_START = "com.finnuen.finnphone.action.LINK_START"
    const val ACTION_STOP = "com.finnuen.finnphone.action.LINK_STOP"
    const val ACTION_DISCONNECT = "com.finnuen.finnphone.action.LINK_DISCONNECT"

    fun start(context: Context) {
      ContextCompat.startForegroundService(
          context, Intent(context, LinkService::class.java).setAction(ACTION_START))
    }

    fun stop(context: Context) {
      context.startService(Intent(context, LinkService::class.java).setAction(ACTION_STOP))
    }
  }

  private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
  private var watch: Job? = null

  override fun onBind(intent: Intent?): IBinder? = null

  override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
    when (intent?.action) {
      ACTION_STOP -> {
        stopSelf()
        return START_NOT_STICKY
      }
      ACTION_DISCONNECT -> {
        Link.disconnect()
        stopSelf()
        return START_NOT_STICKY
      }
    }

    startForegroundCompat()
    if (watch == null) {
      // The reason for the service is the live connection: when it ends, the
      // service ends too and the notification goes away.
      watch = scope.launch {
        Link.phase.collect { phase ->
          if (phase == Link.Phase.Error || phase == Link.Phase.Idle) stopSelf()
        }
      }
    }
    return START_NOT_STICKY
  }

  override fun onDestroy() {
    watch?.cancel()
    watch = null
    scope.cancel()
    ServiceCompat.stopForeground(this, ServiceCompat.STOP_FOREGROUND_REMOVE)
    super.onDestroy()
  }

  private fun startForegroundCompat() {
    val manager = getSystemService(NotificationManager::class.java)
    if (Build.VERSION.SDK_INT >= 26) {
      val channel = NotificationChannel(
          CHANNEL_ID, getString(R.string.app_name), NotificationManager.IMPORTANCE_LOW)
      channel.description = "The connection to the computer"
      manager.createNotificationChannel(channel)
    }
    ServiceCompat.startForeground(
        this,
        NOTIFICATION_ID,
        buildNotification(),
        if (Build.VERSION.SDK_INT >= 34) {
          ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE
        } else {
          0
        })
  }

  private fun buildNotification(): Notification {
    val pc = Link.session.value?.pcName.orEmpty()
    val open = PendingIntent.getActivity(
        this,
        0,
        Intent(this, MainActivity::class.java),
        PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
    val disconnect = PendingIntent.getService(
        this,
        1,
        Intent(this, LinkService::class.java).setAction(ACTION_DISCONNECT),
        PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)

    return NotificationCompat.Builder(this, CHANNEL_ID)
        .setContentTitle("finnPhone")
        .setContentText(if (pc.isEmpty()) "Connected" else "Connected to $pc")
        .setSmallIcon(R.drawable.ic_notification)
        .setOngoing(true)
        .setContentIntent(open)
        .addAction(0, "Disconnect", disconnect)
        .build()
  }
}
