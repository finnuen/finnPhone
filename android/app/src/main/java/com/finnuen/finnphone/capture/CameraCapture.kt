package com.finnuen.finnphone.capture

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.graphics.SurfaceTexture
import android.hardware.camera2.CameraCaptureSession
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CameraManager
import android.hardware.camera2.CaptureRequest
import android.os.Handler
import android.os.HandlerThread
import android.util.Log
import android.util.Size
import android.view.Surface
import android.view.WindowManager
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min

// The phone's camera into the H.264 encoder. Camera2 writes into a
// SurfaceTexture; GlRotator draws it onto the encoder's input surface with the
// SurfaceTexture's own transform, which is what turns the buffer upright for
// the current orientation. The encoder is sized to the rotated camera size, so
// the picture keeps its aspect ratio.
class CameraCapture(
    private val context: Context,
    private val lensFacing: Int,
    private val overCable: Boolean,
    private val maxEdgeHint: Int,
    private val sink: H264Encoder.Sink,
) {
  private val encoder = H264Encoder(sink)
  private val running = AtomicBoolean(false)
  private var gl: GlRotator? = null
  private var camera: CameraDevice? = null
  private var session: CameraCaptureSession? = null
  private var thread: HandlerThread? = null
  private var handler: Handler? = null
  private var characteristics: CameraCharacteristics? = null
  private var cameraSurface: Surface? = null

  val captureWidth: Int get() = encoder.width
  val captureHeight: Int get() = encoder.height

  fun start(): Boolean {
    if (context.checkSelfPermission(Manifest.permission.CAMERA) !=
        PackageManager.PERMISSION_GRANTED) {
      sink.onError("The camera needs Android's permission.")
      return false
    }
    val manager = context.getSystemService(Context.CAMERA_SERVICE) as? CameraManager
    if (manager == null || manager.cameraIdList.isEmpty()) {
      sink.onError("This phone has no camera.")
      return false
    }
    val id = manager.cameraIdList.firstOrNull {
      manager.getCameraCharacteristics(it).get(CameraCharacteristics.LENS_FACING) == lensFacing
    } ?: manager.cameraIdList.first()

    val chars = try {
      manager.getCameraCharacteristics(id)
    } catch (e: Exception) {
      sink.onError("The camera could not be read: ${e.message}")
      return false
    }
    characteristics = chars
    val sizes = chars.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)
        ?.getOutputSizes(SurfaceTexture::class.java)
    if (sizes.isNullOrEmpty()) {
      sink.onError("The camera offers no picture size.")
      return false
    }

    val chosen = chooseSize(sizes, targetAspect(chars))
    val rotation = rotationDegrees(chars)
    val swap = rotation == 90 || rotation == 270
    val encW = (if (swap) chosen.height else chosen.width) and 0xFFFFFFFE.toInt()
    val encH = (if (swap) chosen.width else chosen.height) and 0xFFFFFFFE.toInt()

    if (!encoder.configure(encW, encH, overCable)) return false
    val surface = encoder.inputSurface ?: return false

    val rotator = GlRotator(surface, encW, encH, chosen.width, chosen.height)
    if (!rotator.start()) {
      sink.onError("The camera's OpenGL step did not start.")
      encoder.stop()
      return false
    }
    gl = rotator
    cameraSurface = rotator.inputSurface

    thread = HandlerThread("finnPhoneCamera").apply { start() }
    handler = Handler(thread!!.looper)
    running.set(true)
    try {
      manager.openCamera(id, deviceCallback, handler)
    } catch (e: Exception) {
      sink.onError("The camera did not open: ${e.message}")
      stop()
      return false
    }
    Log.i(
        "finnPhone",
        "camera $id ${chosen.width}x${chosen.height} rotated $rotation -> ${encW}x${encH}")
    return true
  }

  fun requestKeyframe() = encoder.requestKeyframe()

  fun stop() {
    running.set(false)
    try {
      session?.close()
    } catch (_: Exception) {
    }
    session = null
    try {
      camera?.close()
    } catch (_: Exception) {
    }
    camera = null
    cameraSurface = null
    gl?.stop()
    gl = null
    encoder.stop()
    thread?.quitSafely()
    try {
      thread?.join(1000)
    } catch (_: InterruptedException) {
    }
    thread = null
    handler = null
  }

  // The sensor's own shape. A size with this aspect is the full sensor: the
  // HAL has nothing to crop and no reason to squeeze, so the picture is the
  // most faithful one the camera can give.
  private fun targetAspect(chars: CameraCharacteristics): Float {
    val active = chars.get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE)
    if (active != null && active.height() > 0 && active.width() > 0) {
      return active.width().toFloat() / active.height()
    }
    return 16f / 9f
  }

  // Prefers the sensor's aspect within the link's size cap, and the largest
  // such size. When nothing fits the cap, the smallest picture is picked
  // rather than the largest.
  private fun chooseSize(sizes: Array<Size>, targetAspect: Float): Size {
    val even = sizes.filter {
      it.width % 2 == 0 && it.height % 2 == 0 && min(it.width, it.height) >= 240
    }
    val pool = if (even.isNotEmpty()) even else sizes.toList()
    val capped = pool.filter { max(it.width, it.height) <= maxEdgeHint }
    val within = if (capped.isNotEmpty()) {
      capped
    } else {
      pool.sortedBy { max(it.width, it.height) }.take(1)
    }
    val matching = within.filter {
      abs(it.width.toFloat() / it.height - targetAspect) < 0.02f
    }
    val list = if (matching.isNotEmpty()) matching else within
    return list.maxByOrNull { max(it.width, it.height) } ?: sizes[0]
  }

  // How far the camera buffer turns to stand upright in the phone's current
  // orientation. Only the encoder's dimensions depend on it: the picture itself
  // is turned by SurfaceTexture's own transform, which already knows this. The
  // front sensor reads the other way round, which is why its formula adds the
  // display rotation instead of subtracting.
  private fun rotationDegrees(chars: CameraCharacteristics): Int {
    val sensor = chars.get(CameraCharacteristics.SENSOR_ORIENTATION) ?: 0
    val wm = context.getSystemService(Context.WINDOW_SERVICE) as WindowManager
    @Suppress("DEPRECATION")
    val display = when (wm.defaultDisplay.rotation) {
      Surface.ROTATION_90 -> 90
      Surface.ROTATION_180 -> 180
      Surface.ROTATION_270 -> 270
      else -> 0
    }
    return if (chars.get(CameraCharacteristics.LENS_FACING) ==
        CameraCharacteristics.LENS_FACING_FRONT) {
      (sensor + display) % 360
    } else {
      (sensor - display + 360) % 360
    }
  }

  private val deviceCallback = object : CameraDevice.StateCallback() {
    override fun onOpened(device: CameraDevice) {
      if (!running.get()) {
        device.close()
        return
      }
      camera = device
      val surface = cameraSurface
      if (surface == null) {
        sink.onError("The camera surface vanished.")
        return
      }
      try {
        @Suppress("DEPRECATION")
        device.createCaptureSession(listOf(surface), sessionCallback, handler)
      } catch (e: Exception) {
        sink.onError("The camera session did not start: ${e.message}")
      }
    }

    override fun onDisconnected(device: CameraDevice) {
      device.close()
      if (running.get()) sink.onError("The camera was taken by another app.")
    }

    override fun onError(device: CameraDevice, error: Int) {
      device.close()
      if (running.get()) sink.onError("The camera failed (error $error).")
    }
  }

  private val sessionCallback = object : CameraCaptureSession.StateCallback() {
    override fun onConfigured(configured: CameraCaptureSession) {
      if (!running.get()) {
        configured.close()
        return
      }
      session = configured
      val surface = cameraSurface ?: return
      val device = camera ?: return
      val chars = characteristics
      try {
        val request = device.createCaptureRequest(CameraDevice.TEMPLATE_RECORD)
        request.addTarget(surface)
        request.set(CaptureRequest.CONTROL_MODE, CaptureRequest.CONTROL_MODE_AUTO)
        request.set(CaptureRequest.CONTROL_AE_MODE, CaptureRequest.CONTROL_AE_MODE_ON)
        val focusModes = chars?.get(CameraCharacteristics.CONTROL_AF_AVAILABLE_MODES)
        if (focusModes?.contains(CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE) == true) {
          request.set(
              CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE)
        }
        // 30 fps is the most the encoder asks for; a higher sensor rate would
        // only fill the SurfaceTexture queue and get dropped there.
        val ranges = chars?.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES)
        val range = ranges?.filter { it.upper <= 30 }?.maxByOrNull { it.upper }
            ?: ranges?.minByOrNull { it.upper }
        if (range != null) request.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, range)

        configured.setRepeatingRequest(request.build(), null, handler)
        encoder.start()
      } catch (e: Exception) {
        sink.onError("The camera could not start streaming: ${e.message}")
      }
    }

    override fun onConfigureFailed(configured: CameraCaptureSession) {
      if (running.get()) sink.onError("The camera refused this picture size.")
    }
  }
}
