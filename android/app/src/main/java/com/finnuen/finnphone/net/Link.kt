package com.finnuen.finnphone.net

import com.finnuen.finnphone.capture.CameraControl
import com.finnuen.finnphone.data.Settings
import com.finnuen.finnphone.service.ControlService
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.InputStream
import java.io.OutputStream
import java.net.InetSocketAddress
import java.net.Socket

// The control connection. It stays up for as long as the session lasts, carries
// the keepalive, and tells the capture side when the computer wants a keyframe.
object Link {
  enum class Phase { Idle, Connecting, Connected, Error }

  data class Session(
      val sid: String,
      val host: String,
      val port: Int,
      val pcName: String,
      val videoPort: Int,
      val tetherPort: Int,
  )

  sealed class Outcome {
    data object Ok : Outcome()
    data object NeedPin : Outcome()
    data class Failed(val reason: String) : Outcome()
  }

  val phase = MutableStateFlow(Phase.Idle)
  val message = MutableStateFlow("")
  val session = MutableStateFlow<Session?>(null)
  val keyframeRequests = MutableStateFlow(0)

  private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
  private var socket: Socket? = null
  private var reader: LineReader? = null
  private var writer: OutputStream? = null
  private var readJob: Job? = null
  private var pingJob: Job? = null

  suspend fun connect(
      host: String,
      port: Int,
      pin: String?,
      deviceName: String,
  ): Outcome = withContext(Dispatchers.IO) {
    teardown()
    message.value = ""
    phase.value = Phase.Connecting

    if (pin.isNullOrBlank() && Settings.token.isEmpty()) {
      phase.value = Phase.Idle
      return@withContext Outcome.NeedPin
    }

    val s = Socket()
    try {
      s.tcpNoDelay = true
      s.connect(InetSocketAddress(host, port), 4000)
      s.soTimeout = 6000

      val out = s.getOutputStream()
      val input = LineReader(s.getInputStream())

      val nonce = randomHex(16)
      val auth = if (!pin.isNullOrBlank()) {
        "pin:$pin"
      } else {
        "hmac:" + hmacSha256Hex(Settings.token, nonce)
      }
      out.write("HELLO ${Proto.VERSION} ${b64Encode(deviceName)} $nonce $auth\n".toByteArray(Charsets.UTF_8))
      out.flush()

      val reply = input.readLine()
      if (reply == null) {
        s.close()
        phase.value = Phase.Idle
        return@withContext Outcome.Failed("The computer did not answer.")
      }

      if (!reply.startsWith("WELCOME")) {
        s.close()
        phase.value = Phase.Idle
        val reason = reply.removePrefix("DENY").trim()
        return@withContext when (reason) {
          "pin" -> Outcome.NeedPin
          "auth" -> {
            Settings.token = ""
            Outcome.NeedPin
          }
          "busy" -> Outcome.Failed("That computer is already connected to another phone.")
          "locked" -> Outcome.Failed("Too many wrong PINs. Wait five minutes.")
          "proto" -> Outcome.Failed("This phone and that computer speak different versions.")
          else -> Outcome.Failed("The computer refused the connection.")
        }
      }

      val fields = reply.split(' ')
      val sid = fields.getOrNull(2).orEmpty()
      if (sid.length != 32) {
        s.close()
        phase.value = Phase.Idle
        return@withContext Outcome.Failed("The computer sent a malformed answer.")
      }

      val tokenAt = fields.indexOf("TOKEN")
      if (tokenAt > 0 && tokenAt + 1 < fields.size) {
        Settings.token = fields[tokenAt + 1]
      }

      // The computer may run its video port somewhere else than 5322; it says
      // where, and the phone does not guess.
      val vportAt = fields.indexOf("VPORT")
      val videoPort = if (vportAt > 0 && vportAt + 1 < fields.size) {
        fields[vportAt + 1].toIntOrNull() ?: Proto.VIDEO_PORT
      } else {
        Proto.VIDEO_PORT
      }
      val tportAt = fields.indexOf("TPORT")
      val tetherPort = if (tportAt > 0 && tportAt + 1 < fields.size) {
        fields[tportAt + 1].toIntOrNull() ?: Proto.TETHER_PORT
      } else {
        Proto.TETHER_PORT
      }

      s.soTimeout = 0
      socket = s
      reader = input
      writer = out
      session.value = Session(
          sid = sid,
          host = host,
          port = port,
          pcName = b64Decode(fields.getOrNull(3).orEmpty()).ifEmpty { "PC" },
          videoPort = videoPort,
          tetherPort = tetherPort,
      )
      Settings.lastHost = host
      Settings.lastPort = port
      phase.value = Phase.Connected
      startJobs()
      Outcome.Ok
    } catch (e: Exception) {
      try {
        s.close()
      } catch (_: Exception) {
      }
      teardown()
      phase.value = Phase.Idle
      Outcome.Failed(
          "Could not reach that computer on $host:$port.\n\n" +
              "Over Wi-Fi this is usually Windows Firewall: allow finnPhone " +
              "on private networks, or plug the cable in.")
    }
  }

  private fun startJobs() {
    val input = reader ?: return
    readJob = scope.launch {
      var connected = true
      try {
        while (isActive) {
          val line = input.readLine() ?: break
          when {
            line.startsWith("KEYFRAME") -> keyframeRequests.value += 1
            line.startsWith("PING") -> send("PONG")
            line.startsWith("STOP") -> {
              message.value = "The computer ended the session."
              connected = false
              break
            }
            line.startsWith("TAP ") -> {
              val p = line.removePrefix("TAP ").split(' ')
              if (p.size >= 2) {
                ControlService.tap(p[0].toFloatOrNull() ?: 0f, p[1].toFloatOrNull() ?: 0f)
              }
            }
            line.startsWith("SWIPE ") -> {
              val p = line.removePrefix("SWIPE ").split(' ')
              if (p.size >= 5) {
                ControlService.swipe(
                    p[0].toFloatOrNull() ?: 0f,
                    p[1].toFloatOrNull() ?: 0f,
                    p[2].toFloatOrNull() ?: 0f,
                    p[3].toFloatOrNull() ?: 0f,
                    p[4].toLongOrNull() ?: 200L)
              }
            }
            line.startsWith("SCROLL ") -> {
              val p = line.removePrefix("SCROLL ").split(' ')
              if (p.size >= 3) {
                ControlService.scroll(
                    p[0].toFloatOrNull() ?: 0.5f,
                    p[1].toFloatOrNull() ?: 0.5f,
                    p[2].toFloatOrNull() ?: 0f)
              }
            }
            line.startsWith("KEY ") -> ControlService.key(line.removePrefix("KEY ").trim())
            line.startsWith("TEXT ") -> {
              val text = b64Decode(line.removePrefix("TEXT ").trim())
              if (text.isNotEmpty()) ControlService.text(text)
            }
            line.startsWith("COPY") -> {
              val text = ControlService.copyFocusedText()
              if (!text.isNullOrEmpty()) send("CLIP " + b64Encode(text))
            }
            line.startsWith("FILE ") -> {
              val p = line.removePrefix("FILE ").trim().split(' ')
              val name = b64Decode(p.getOrElse(0) { "" })
              val size = p.getOrNull(1)?.toLongOrNull() ?: -1L
              if (name.isNotEmpty() && size >= 0) FileTransfer.receive(input, name, size)
            }
            line.startsWith("CAM ") -> {
              val p = line.removePrefix("CAM ").trim().split(' ')
              when (p[0]) {
                "ROTATE" -> CameraControl.rotate()
                "CROP" -> CameraControl.cycleCrop()
                "LENS" -> CameraControl.flipLens()
                "ZOOMIN" -> CameraControl.zoomIn()
                "ZOOMOUT" -> CameraControl.zoomOut()
                "ZOOMRESET" -> CameraControl.zoomReset()
                "ZOOM" -> p.getOrNull(1)?.toFloatOrNull()?.let { CameraControl.setZoom(it) }
              }
            }
          }
        }
      } catch (_: Exception) {
      } finally {
        val wasConnected = phase.value == Phase.Connected
        teardown()
        if (wasConnected || connected) {
          if (phase.value != Phase.Error) {
            if (message.value.isEmpty()) message.value = "The connection to the computer ended."
            phase.value = Phase.Error
          }
        }
      }
    }
    pingJob = scope.launch {
      while (isActive) {
        delay(5000)
        send("PING")
      }
    }
  }

  @Synchronized
  fun send(line: String) {
    try {
      val out = writer ?: return
      out.write((line + "\n").toByteArray(Charsets.UTF_8))
      out.flush()
    } catch (_: Exception) {
    }
  }

  // Sends one file: the FILE line and its bytes under the same lock, so no
  // keepalive can be written between them. Progress is reported per chunk.
  @Synchronized
  fun sendFile(
      name: String,
      size: Long,
      input: InputStream,
      onProgress: (done: Long, total: Long) -> Unit,
  ): Boolean {
    val out = writer ?: return false
    return try {
      out.write("FILE ${b64Encode(name)} $size\n".toByteArray(Charsets.UTF_8))
      out.flush()
      val buffer = ByteArray(64 * 1024)
      var sent = 0L
      while (sent < size) {
        val want = minOf(buffer.size.toLong(), size - sent).toInt()
        val read = input.read(buffer, 0, want)
        if (read <= 0) return false
        out.write(buffer, 0, read)
        sent += read
        onProgress(sent, size)
      }
      out.flush()
      true
    } catch (_: Exception) {
      false
    }
  }

  fun disconnect() {
    message.value = ""
    teardown()
    phase.value = Phase.Idle
  }

  private fun teardown() {
    pingJob?.cancel()
    pingJob = null
    readJob?.cancel()
    readJob = null
    try {
      socket?.close()
    } catch (_: Exception) {
    }
    socket = null
    reader = null
    writer = null
    session.value = null
  }
}
