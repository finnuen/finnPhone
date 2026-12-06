package com.finnuen.finnphone.capture

import android.content.Context
import android.graphics.Point
import android.hardware.display.DisplayManager
import android.hardware.display.VirtualDisplay
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.media.projection.MediaProjection
import android.os.Bundle
import android.util.Log
import android.view.WindowManager
import java.io.ByteArrayOutputStream
import java.util.concurrent.atomic.AtomicBoolean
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
    private val sink: Sink,
) {
  interface Sink {
    fun onFrame(flags: Int, width: Int, height: Int, data: ByteArray, length: Int)
    fun onError(message: String)
  }

  private var codec: MediaCodec? = null
  private var virtualDisplay: VirtualDisplay? = null
  private var thread: Thread? = null
  private val running = AtomicBoolean(false)
  private var outWidth = 0
  private var outHeight = 0
  private var config: ByteArray? = null

  val captureWidth: Int get() = outWidth
  val captureHeight: Int get() = outHeight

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

    // About 0.20 bits per pixel per frame on the cable, 0.12 over Wi-Fi: the
    // difference between blocky text and clean text at this size.
    val bitsPerPixel = if (overCable) 0.20 else 0.12
    val bitrate = (width.toDouble() * height.toDouble() * 30.0 * bitsPerPixel)
        .toLong()
        .coerceIn(if (overCable) 6_000_000L else 3_000_000L,
                  if (overCable) 30_000_000L else 12_000_000L)
        .toInt()

    val encoder = try {
      MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC)
    } catch (e: Exception) {
      sink.onError("This phone has no H.264 encoder.")
      return false
    }

    // High profile with CABAC compresses this kind of content markedly better
    // than baseline at the same bitrate. Not every encoder takes it, so the
    // attempts go down in quality until one is accepted.
    val attempts = listOf(
        Triple(MediaCodecInfo.CodecProfileLevel.AVCProfileHigh,
               MediaCodecInfo.CodecProfileLevel.AVCLevel51, true),
        Triple(MediaCodecInfo.CodecProfileLevel.AVCProfileHigh,
               MediaCodecInfo.CodecProfileLevel.AVCLevel42, true),
        Triple(MediaCodecInfo.CodecProfileLevel.AVCProfileBaseline,
               MediaCodecInfo.CodecProfileLevel.AVCLevel42, true),
        Triple(-1, -1, false),
    )

    var configured = false
    for ((profile, level, withRateControl) in attempts) {
      val format = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, width, height)
      format.setInteger(
          MediaFormat.KEY_COLOR_FORMAT,
          MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
      format.setInteger(MediaFormat.KEY_BIT_RATE, bitrate)
      format.setInteger(MediaFormat.KEY_FRAME_RATE, 30)
      format.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 2)
      if (profile >= 0) {
        format.setInteger(MediaFormat.KEY_PROFILE, profile)
        format.setInteger(MediaFormat.KEY_LEVEL, level)
      }
      if (withRateControl) {
        format.setInteger(
            MediaFormat.KEY_BITRATE_MODE,
            MediaCodecInfo.EncoderCapabilities.BITRATE_MODE_CBR)
        format.setInteger(MediaFormat.KEY_PRIORITY, 0)
      }
      try {
        encoder.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
        configured = true
        Log.i(
            "finnPhone",
            "encoder ${encoder.name} ${width}x${height} profile=$profile level=$level " +
                "bitrate=${bitrate / 1000}kbps cable=$overCable")
        break
      } catch (e: Exception) {
        Log.w("finnPhone", "encoder refused profile=$profile level=$level: ${e.message}")
      }
    }
    if (!configured) {
      encoder.release()
      sink.onError("The H.264 encoder refused every setting for this screen size.")
      return false
    }

    val surface = encoder.createInputSurface()
    encoder.start()
    codec = encoder
    outWidth = width
    outHeight = height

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
      running.set(true)
      thread = Thread({ drain() }, "finnPhoneEncoder").apply { start() }
      true
    } catch (e: Exception) {
      sink.onError("Screen capture could not start: ${e.message}")
      stop()
      false
    }
  }

  fun requestKeyframe() {
    try {
      val params = Bundle()
      params.putInt(MediaCodec.PARAMETER_KEY_REQUEST_SYNC_FRAME, 0)
      codec?.setParameters(params)
    } catch (_: Exception) {
    }
  }

  fun stop() {
    running.set(false)
    try {
      virtualDisplay?.release()
    } catch (_: Exception) {
    }
    virtualDisplay = null
    try {
      thread?.join(1000)
    } catch (_: InterruptedException) {
    }
    thread = null
    try {
      codec?.stop()
    } catch (_: Exception) {
    }
    try {
      codec?.release()
    } catch (_: Exception) {
    }
    codec = null
  }

  private fun drain() {
    val c = codec ?: return
    val info = MediaCodec.BufferInfo()
    try {
      while (running.get()) {
        when (val index = c.dequeueOutputBuffer(info, 10_000)) {
          MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
            val f = c.outputFormat
            outWidth = f.getInteger(MediaFormat.KEY_WIDTH)
            outHeight = f.getInteger(MediaFormat.KEY_HEIGHT)
            config = readConfig(f)
          }
          MediaCodec.INFO_TRY_AGAIN_LATER -> Unit
          else -> if (index >= 0) {
            val buffer = c.getOutputBuffer(index)
            if (buffer != null && info.size > 0) {
              val bytes = ByteArray(info.size)
              buffer.position(info.offset)
              buffer.limit(info.offset + info.size)
              buffer.get(bytes)
              val key = (info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0 &&
                  (info.flags and MediaCodec.BUFFER_FLAG_KEY_FRAME) != 0
              val payload = if (key) withConfig(bytes) else bytes
              sink.onFrame(if (key) 1 else 0, outWidth, outHeight, payload, payload.size)
            }
            c.releaseOutputBuffer(index, false)
            if ((info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) break
          }
        }
      }
    } catch (e: Exception) {
      if (running.get()) sink.onError("Screen capture stopped: ${e.message}")
    }
  }

  // SPS and PPS as the encoder reported them, kept so they can be sent in front
  // of every keyframe: a decoder that joins late then has what it needs.
  private fun readConfig(format: MediaFormat): ByteArray {
    val out = ByteArrayOutputStream()
    for (name in listOf("csd-0", "csd-1")) {
      val buf = format.getByteBuffer(name) ?: continue
      val arr = ByteArray(buf.remaining())
      buf.get(arr)
      out.write(arr)
    }
    return out.toByteArray()
  }

  private fun withConfig(frame: ByteArray): ByteArray {
    val prefix = config ?: return frame
    val out = ByteArray(prefix.size + frame.size)
    System.arraycopy(prefix, 0, out, 0, prefix.size)
    System.arraycopy(frame, 0, out, prefix.size, frame.size)
    return out
  }
}
