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
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.util.Log
import androidx.core.app.NotificationCompat
import androidx.core.app.ServiceCompat
import androidx.core.content.ContextCompat
import com.finnuen.finnphone.MainActivity
import com.finnuen.finnphone.R
import com.finnuen.finnphone.capture.CameraCapture
import com.finnuen.finnphone.capture.CameraControl
import com.finnuen.finnphone.capture.H264Encoder
import com.finnuen.finnphone.data.Settings
import com.finnuen.finnphone.net.Link
import com.finnuen.finnphone.net.Proto
import com.finnuen.finnphone.net.VideoStreamer
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch

// The camera counterpart of MirrorService: the same video stream to the
// computer, but the picture comes from a lens instead of the screen. Android
// only lets a camera foreground service hold the camera, so this service
// exists for the same reason MirrorService does.
//
// The framing controls (lens, rotation, crop, zoom) live in CameraControl and
// are watched here: a zoom change goes to the running session, anything that
// changes the picture's dimensions restarts the capture.
class CameraService : Service() {
  companion object {
    private const val TAG = "finnPhone"
    private const val CHANNEL_ID = "camera"
    private const val NOTIFICATION_ID = 2

    const val ACTION_START = "com.finnuen.finnphone.action.CAMERA_START"
    const val ACTION_STOP = "com.finnuen.finnphone.action.CAMERA_STOP"

    private const val EXTRA_HOST = "host"
    private const val EXTRA_VIDEO_PORT = "video_port"
    private const val EXTRA_SID = "sid"
    private const val EXTRA_PC = "pc"

    fun start(context: Context, session: Link.Session) {
      val intent = Intent(context, CameraService::class.java).apply {
        action = ACTION_START
        putExtra(EXTRA_HOST, session.host)
        putExtra(EXTRA_VIDEO_PORT, session.videoPort)
        putExtra(EXTRA_SID, session.sid)
        putExtra(EXTRA_PC, session.pcName)
      }
      ContextCompat.startForegroundService(context, intent)
    }

    fun stop(context: Context) {
      context.startService(Intent(context, CameraService::class.java).setAction(ACTION_STOP))
    }
  }

  private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
  private var video: VideoStreamer? = null
  private var capture: CameraCapture? = null
  private var linkJob: Job? = null
  private var keyframeJob: Job? = null
  private var controlJob: Job? = null
  private var applied: CameraControl.State? = null
  private var host = ""
  private var pcName = ""
  private var maxEdge = 1280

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

    host = intent.getStringExtra(EXTRA_HOST).orEmpty()
    val videoPort = intent.getIntExtra(EXTRA_VIDEO_PORT, Proto.VIDEO_PORT)
    val sid = intent.getStringExtra(EXTRA_SID).orEmpty()
    pcName = intent.getStringExtra(EXTRA_PC).orEmpty()

    startForegroundCompat()
    if (sid.isEmpty()) {
      stopSelf()
      return START_NOT_STICKY
    }

    // The socket work must not happen on the main thread, or the connect
    // throws NetworkOnMainThreadException.
    scope.launch(Dispatchers.IO) {
      val streamer = VideoStreamer(host, videoPort, sid)
      if (!streamer.connect()) {
        Log.w(TAG, "video connect to $host:$videoPort failed")
        Link.message.value = "The computer dropped the video connection."
        Handler(Looper.getMainLooper()).post { stopSelf() }
        return@launch
      }
      video = streamer

      // The computer says how big a picture it can decode; the camera picks
      // its size from it.
      maxEdge = if (host == "127.0.0.1") 1920 else 1280
      val hint = streamer.readHint()
      if (hint != null) {
        Log.i(TAG, "video hint: $hint")
        val parts = hint.trim().split(' ')
        if (parts.size >= 2 && parts[0] == "SCALE") {
          val edge = parts[1].toIntOrNull()
          if (edge != null && edge in 480..2160) maxEdge = edge
        }
      }
      Handler(Looper.getMainLooper()).post {
        watchControls()
        startCapture()
      }
    }

    return START_NOT_STICKY
  }

  // Lens, rotation, crop and zoom, from the phone's buttons or the computer's
  // commands - both write to the same place.
  private fun watchControls() {
    if (controlJob != null) return
    controlJob = scope.launch {
      CameraControl.state.collect { state ->
        val previous = applied
        applied = state
        val cap = capture ?: return@collect
        if (previous == null) return@collect
        if (state.lens != previous.lens || state.rotation != previous.rotation ||
            state.crop != previous.crop) {
          Log.i(TAG, "camera reframed: lens ${state.lens} turn ${state.rotation} crop ${state.crop}")
          cap.stop()
          capture = null
          startCapture()
        } else if (state.zoom != previous.zoom) {
          cap.setZoom(state.zoom)
        }
      }
    }
  }

  private fun startCapture() {
    val streamer = video ?: return
    if (capture != null) return
    val state = CameraControl.state.value
    applied = state
    val cap = CameraCapture(
        this,
        state.lens,
        host == "127.0.0.1",
        maxEdge,
        state.rotation,
        state.crop,
        object : H264Encoder.Sink {
          override fun onFrame(flags: Int, width: Int, height: Int, data: ByteArray, length: Int) {
            streamer.send(flags, width, height, data, length)
          }

          override fun onError(message: String) {
            Log.w(TAG, "camera: $message")
            Link.message.value = message
            Handler(Looper.getMainLooper()).post { stopSelf() }
          }
        })

    if (!cap.start()) {
      stopSelf()
      return
    }
    capture = cap
    Settings.cameraRunning = true
    Log.i(TAG, "camera ${cap.captureWidth}x${cap.captureHeight} lens ${state.lens}")

    keyframeJob?.cancel()
    keyframeJob = scope.launch {
      Link.keyframeRequests.collect { cap.requestKeyframe() }
    }
    if (linkJob == null) {
      linkJob = scope.launch {
        Link.phase.collect { phase ->
          if (phase == Link.Phase.Error || phase == Link.Phase.Idle) stopSelf()
        }
      }
    }
  }

  override fun onDestroy() {
    keyframeJob?.cancel()
    keyframeJob = null
    linkJob?.cancel()
    linkJob = null
    controlJob?.cancel()
    controlJob = null
    scope.cancel()
    capture?.stop()
    capture = null
    video?.close()
    video = null
    Settings.cameraRunning = false
    Log.i(TAG, "camera service stopped")
    ServiceCompat.stopForeground(this, ServiceCompat.STOP_FOREGROUND_REMOVE)
    super.onDestroy()
  }

  private fun startForegroundCompat() {
    val manager = getSystemService(NotificationManager::class.java)
    if (Build.VERSION.SDK_INT >= 26) {
      val channel = NotificationChannel(
          CHANNEL_ID,
          getString(R.string.app_name),
          NotificationManager.IMPORTANCE_LOW)
      channel.description = "Using this phone's camera"
      manager.createNotificationChannel(channel)
    }

    ServiceCompat.startForeground(
        this,
        NOTIFICATION_ID,
        buildNotification(),
        if (Build.VERSION.SDK_INT >= 29) {
          ServiceInfo.FOREGROUND_SERVICE_TYPE_CAMERA
        } else {
          0
        })
  }

  private fun buildNotification(): Notification {
    val open = PendingIntent.getActivity(
        this,
        0,
        Intent(this, MainActivity::class.java),
        PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
    val stop = PendingIntent.getService(
        this,
        1,
        Intent(this, CameraService::class.java).setAction(ACTION_STOP),
        PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)

    return NotificationCompat.Builder(this, CHANNEL_ID)
        .setContentTitle("finnPhone")
        .setContentText(if (pcName.isEmpty()) "Camera running" else "Camera to $pcName")
        .setSmallIcon(R.drawable.ic_notification)
        .setOngoing(true)
        .setContentIntent(open)
        .addAction(0, "Stop", stop)
        .build()
  }
}
