package com.finnuen.finnphone.service

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.media.projection.MediaProjection
import android.media.projection.MediaProjectionManager
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.util.Log
import androidx.core.app.NotificationCompat
import androidx.core.app.ServiceCompat
import androidx.core.content.ContextCompat
import com.finnuen.finnphone.MainActivity
import com.finnuen.finnphone.R
import com.finnuen.finnphone.data.Settings
import com.finnuen.finnphone.capture.H264Encoder
import com.finnuen.finnphone.capture.ScreenCapture
import com.finnuen.finnphone.net.Link
import com.finnuen.finnphone.net.Proto
import com.finnuen.finnphone.net.VideoStreamer
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch

// Keeps the capture and the video stream alive while the phone is doing
// something else. Android 14 only lets a mediaProjection foreground service
// touch MediaProjection, so this is not optional.
//
// Order matters here: startForeground with the mediaProjection type must come
// before getMediaProjection, and the socket work must not happen on the main
// thread, or the connect throws NetworkOnMainThreadException.
class MirrorService : Service() {
  companion object {
    private const val TAG = "finnPhone"
    private const val CHANNEL_ID = "mirror"
    private const val NOTIFICATION_ID = 1

    const val ACTION_START = "com.finnuen.finnphone.action.START"
    const val ACTION_STOP = "com.finnuen.finnphone.action.STOP"

    private const val EXTRA_RESULT_CODE = "result_code"
    private const val EXTRA_RESULT_DATA = "result_data"
    private const val EXTRA_HOST = "host"
    private const val EXTRA_VIDEO_PORT = "video_port"
    private const val EXTRA_SID = "sid"
    private const val EXTRA_PC = "pc"

    fun start(context: Context, resultCode: Int, data: Intent, session: Link.Session) {
      val intent = Intent(context, MirrorService::class.java).apply {
        action = ACTION_START
        putExtra(EXTRA_RESULT_CODE, resultCode)
        putExtra(EXTRA_RESULT_DATA, data)
        putExtra(EXTRA_HOST, session.host)
        putExtra(EXTRA_VIDEO_PORT, session.videoPort)
        putExtra(EXTRA_SID, session.sid)
        putExtra(EXTRA_PC, session.pcName)
      }
      ContextCompat.startForegroundService(context, intent)
    }
  }

  private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
  private var video: VideoStreamer? = null
  private var capture: ScreenCapture? = null
  private var projection: MediaProjection? = null
  private var linkJob: Job? = null
  private var keyframeJob: Job? = null

  override fun onBind(intent: Intent?): IBinder? = null

  override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
    if (intent == null) {
      stopSelf()
      return START_NOT_STICKY
    }
    if (intent.action == ACTION_STOP) {
      stopSelf()
      return START_NOT_STICKY
    }

    val resultCode = intent.getIntExtra(EXTRA_RESULT_CODE, 0)
    val data: Intent? = if (Build.VERSION.SDK_INT >= 33) {
      intent.getParcelableExtra(EXTRA_RESULT_DATA, Intent::class.java)
    } else {
      @Suppress("DEPRECATION")
      intent.getParcelableExtra(EXTRA_RESULT_DATA)
    }
    val host = intent.getStringExtra(EXTRA_HOST).orEmpty()
    val videoPort = intent.getIntExtra(EXTRA_VIDEO_PORT, Proto.VIDEO_PORT)
    val sid = intent.getStringExtra(EXTRA_SID).orEmpty()
    val pcName = intent.getStringExtra(EXTRA_PC).orEmpty()

    startForegroundCompat(pcName)

    if (resultCode == 0 || data == null || sid.isEmpty()) {
      Log.w(TAG, "start refused: resultCode=$resultCode sid=${sid.length}")
      stopSelf()
      return START_NOT_STICKY
    }

    val manager = getSystemService(MediaProjectionManager::class.java)
    val mediaProjection = try {
      manager.getMediaProjection(resultCode, data)
    } catch (e: Exception) {
      Log.w(TAG, "getMediaProjection failed: ${e.message}")
      null
    }
    if (mediaProjection == null) {
      stopSelf()
      return START_NOT_STICKY
    }
    projection = mediaProjection

    mediaProjection.registerCallback(object : MediaProjection.Callback() {
      override fun onStop() {
        Log.i(TAG, "projection stopped by the system")
        stopSelf()
      }
    }, Handler(Looper.getMainLooper()))

    // Everything below talks to the network or to MediaCodec, so it goes off
    // the main thread.
    scope.launch(Dispatchers.IO) {
      val streamer = VideoStreamer(host, videoPort, sid)
      if (!streamer.connect()) {
        Log.w(TAG, "video connect to $host:$videoPort failed")
        withContextMain {
          Link.message.value = "The computer dropped the video connection."
          stopSelf()
        }
        return@launch
      }
      Log.i(TAG, "video connected to $host:$videoPort")
      video = streamer

      // The computer says how big a picture it can decode. Over the cable that
      // is 1920 when it has a GPU decoder and 1280 when it does not.
      var maxEdge = if (host == "127.0.0.1") 1920 else 1280
      val hint = streamer.readHint()
      if (hint != null) {
        Log.i(TAG, "video hint: $hint")
        val parts = hint.trim().split(' ')
        if (parts.size >= 2 && parts[0] == "SCALE") {
          val edge = parts[1].toIntOrNull()
          if (edge != null && edge in 480..2160) maxEdge = edge
        }
      } else {
        Log.i(TAG, "video hint: none, using $maxEdge")
      }

      val cap = ScreenCapture(this@MirrorService, mediaProjection, host == "127.0.0.1",
        maxEdge,
        object : H264Encoder.Sink {
        override fun onFrame(flags: Int, width: Int, height: Int, data: ByteArray, length: Int) {
          streamer.send(flags, width, height, data, length)
        }

        override fun onError(message: String) {
          Log.w(TAG, "capture: $message")
          Link.message.value = message
          stopSelf()
        }
      })

      if (!cap.start()) {
        Log.w(TAG, "capture did not start")
        runOnMain { stopSelf() }
        return@launch
      }
      capture = cap
      Settings.mirrorRunning = true
      runOnMain {
        Log.i(TAG, "mirroring ${cap.captureWidth}x${cap.captureHeight}")
        keyframeJob = scope.launch {
          Link.keyframeRequests.collect { cap.requestKeyframe() }
        }
        linkJob = scope.launch {
          Link.phase.collect { phase ->
            if (phase == Link.Phase.Error || phase == Link.Phase.Idle) stopSelf()
          }
        }
      }
    }

    return START_NOT_STICKY
  }

  private suspend fun withContextMain(block: () -> Unit) {
    kotlinx.coroutines.withContext(Dispatchers.Main.immediate) { block() }
  }

  private fun runOnMain(block: () -> Unit) {
    Handler(Looper.getMainLooper()).post(block)
  }

  override fun onDestroy() {
    keyframeJob?.cancel()
    linkJob?.cancel()
    scope.cancel()
    capture?.stop()
    capture = null
    video?.close()
    video = null
    Settings.mirrorRunning = false
    try {
      projection?.stop()
    } catch (_: Exception) {
    }
    projection = null
    Log.i(TAG, "service stopped")
    ServiceCompat.stopForeground(this, ServiceCompat.STOP_FOREGROUND_REMOVE)
    super.onDestroy()
  }

  private fun startForegroundCompat(pcName: String) {
    val manager = getSystemService(NotificationManager::class.java)
    if (Build.VERSION.SDK_INT >= 26) {
      val channel = NotificationChannel(
          CHANNEL_ID,
          getString(R.string.app_name),
          NotificationManager.IMPORTANCE_LOW)
      channel.description = "Mirroring this phone's screen"
      manager.createNotificationChannel(channel)
    }

    ServiceCompat.startForeground(
        this,
        NOTIFICATION_ID,
        buildNotification(pcName),
        if (Build.VERSION.SDK_INT >= 29) {
          ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION
        } else {
          0
        })
  }

  private fun buildNotification(pcName: String): Notification {
    val open = PendingIntent.getActivity(
        this,
        0,
        Intent(this, MainActivity::class.java),
        PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
    val stop = PendingIntent.getService(
        this,
        1,
        Intent(this, MirrorService::class.java).setAction(ACTION_STOP),
        PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)

    return NotificationCompat.Builder(this, CHANNEL_ID)
        .setContentTitle("finnPhone")
        .setContentText(if (pcName.isEmpty()) "Mirroring the screen" else "Mirroring to $pcName")
        .setSmallIcon(R.drawable.ic_notification)
        .setOngoing(true)
        .setContentIntent(open)
        .addAction(0, "Stop", stop)
        .build()
  }
}
