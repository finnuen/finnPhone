package com.finnuen.finnphone.net

import java.io.BufferedOutputStream
import java.io.OutputStream
import java.net.InetSocketAddress
import java.net.Socket
// One H.264 packet per access unit. The 13 byte header is written by hand
// because the PC side reads it as little endian fields, not text.
class VideoStreamer(
    private val host: String,
    private val port: Int,
    private val sid: String,
) {
  private var socket: Socket? = null
  private var out: OutputStream? = null
  private var input: java.io.BufferedReader? = null

  @Synchronized
  fun connect(): Boolean {
    closeLocked()
    return try {
      val s = Socket()
      s.tcpNoDelay = true
      s.connect(InetSocketAddress(host, port), 4000)
      val os = BufferedOutputStream(s.getOutputStream(), 256 * 1024)
      os.write("VIDEO ${Proto.VERSION} $sid\n".toByteArray(Charsets.US_ASCII))
      os.flush()
      socket = s
      out = os
      input = java.io.BufferedReader(java.io.InputStreamReader(s.getInputStream(), Charsets.US_ASCII))
      true
    } catch (e: Exception) {
      android.util.Log.w("finnPhone", "video socket: ${e.message}")
      false
    }
  }

  // The computer says how large a picture it can decode, in one line, before
  // any frame flows. Null when it says nothing (an older build).
  @Synchronized
  fun readHint(timeoutMs: Int = 1500): String? {
    val reader = input ?: return null
    val s = socket ?: return null
    return try {
      s.soTimeout = timeoutMs
      val line = reader.readLine()
      s.soTimeout = 0
      line
    } catch (e: Exception) {
      android.util.Log.w("finnPhone", "video hint: ${e.message}")
      null
    }
  }

  @Synchronized
  fun send(flags: Int, width: Int, height: Int, data: ByteArray, length: Int): Boolean {
    val os = out ?: return false
    return try {
      val head = ByteArray(13)
      putLe32(head, 0, 9 + length)
      head[4] = flags.toByte()
      putLe32(head, 5, width)
      putLe32(head, 9, height)
      os.write(head)
      os.write(data, 0, length)
      os.flush()
      true
    } catch (_: Exception) {
      closeLocked()
      false
    }
  }

  @Synchronized
  fun close() {
    closeLocked()
  }

  private fun closeLocked() {
    try {
      out?.flush()
    } catch (_: Exception) {
    }
    try {
      socket?.close()
    } catch (_: Exception) {
    }
    socket = null
    out = null
    input = null
  }

  private fun putLe32(dst: ByteArray, offset: Int, value: Int) {
    dst[offset] = (value and 0xFF).toByte()
    dst[offset + 1] = ((value ushr 8) and 0xFF).toByte()
    dst[offset + 2] = ((value ushr 16) and 0xFF).toByte()
    dst[offset + 3] = ((value ushr 24) and 0xFF).toByte()
  }
}
