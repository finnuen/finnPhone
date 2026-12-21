package com.finnuen.finnphone.capture

import android.content.Context
import android.graphics.Point
import android.hardware.display.DisplayManager
import android.hardware.display.VirtualDisplay
import android.media.projection.MediaProjection
import android.view.WindowManager
import kotlin.math.max
import kotlin.math.min

// MediaProjection into a hardware H.264 encoder. The virtual display draws
// straight into the encoder's input surface, so no frame is ever copied in
// Java: the only place a picture lives here is the encoder's output buffer.
class ScreenCapture(
    private val context: Context,
    private val projection: MediaProjection,
    private val overCable: Boolean,
    private val maxEdgeHint: Int,
    private val sink: H264Encoder.Sink,
) {
  private val encoder = H264Encoder(sink)
  private var virtualDisplay: VirtualDisplay? = null

  val captureWidth: Int get() = encoder.width
  val captureHeight: Int get() = encoder.height

  fun start(): Boolean {
    val wm = context.getSystemService(Context.WINDOW_SERVICE) as WindowManager
    @Suppress("DEPRECATION")
    val display = wm.defaultDisplay
    val real = Point()
    @Suppress("DEPRECATION")
    display.getRealSize(real)

    var screenW = real.x
    var screenH = real.y
    if (screenW <= 0 || screenH <= 0) {
      screenW = 720
      screenH = 1280
    }

    // The cable has bandwidth to spare; Wi-Fi does not. A cable also gets the
    // full 1080-class picture instead of a downscale that costs detail - unless
    // the computer said it cannot decode that much.
    val maxEdge = maxEdgeHint.toDouble()
    val scale = min(1.0, maxEdge / max(screenW, screenH))
    var width = (screenW * scale).toInt() and 0xFFFFFFFE.toInt()
    var height = (screenH * scale).toInt() and 0xFFFFFFFE.toInt()
    if (width < 2) width = 2
    if (height < 2) height = 2

    if (!encoder.configure(width, height, overCable)) return false
    val surface = encoder.inputSurface ?: return false

    return try {
      virtualDisplay = projection.createVirtualDisplay(
          "finnPhone",
          width,
          height,
          context.resources.displayMetrics.densityDpi,
          DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR,
          surface,
          null,
          null)
      encoder.start()
      true
    } catch (e: Exception) {
      sink.onError("Screen capture could not start: ${e.message}")
      stop()
      false
    }
  }

  fun requestKeyframe() = encoder.requestKeyframe()

  fun stop() {
    try {
      virtualDisplay?.release()
    } catch (_: Exception) {
    }
    virtualDisplay = null
    encoder.stop()
  }
}
