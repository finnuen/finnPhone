package com.finnuen.finnphone.net

import java.io.ByteArrayOutputStream
import java.security.SecureRandom
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

// Wire format shared with finnPhone.exe. See docs/protocol.md at the root of
// the repository; this file only knows how to spell it.
object Proto {
  const val VERSION = 1
  const val CONTROL_PORT = 5321
  const val VIDEO_PORT = 5322
  const val TETHER_PORT = 5323
  const val DISCOVERY_PORT = 5320
}

data class Announcement(val name: String, val port: Int)

fun parseAnnouncement(line: String): Announcement? {
  val parts = line.trim().split(' ')
  if (parts.size < 4) return null
  if (parts[0] != "FINNPHONE") return null
  if (parts[1] != "1") return null
  val name = b64Decode(parts[2])
  val port = parts[3].toIntOrNull() ?: return null
  if (port !in 1..65535) return null
  return Announcement(name.ifEmpty { "PC" }, port)
}

private const val B64_CHARS =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"

fun b64Encode(text: String): String = b64Encode(text.toByteArray(Charsets.UTF_8))

fun b64Encode(bytes: ByteArray): String {
  val sb = StringBuilder((bytes.size + 2) / 3 * 4)
  var i = 0
  while (i + 2 < bytes.size) {
    val v = ((bytes[i].toInt() and 0xFF) shl 16) or
        ((bytes[i + 1].toInt() and 0xFF) shl 8) or
        (bytes[i + 2].toInt() and 0xFF)
    sb.append(B64_CHARS[(v ushr 18) and 63])
    sb.append(B64_CHARS[(v ushr 12) and 63])
    sb.append(B64_CHARS[(v ushr 6) and 63])
    sb.append(B64_CHARS[v and 63])
    i += 3
  }
  when (bytes.size - i) {
    1 -> {
      val v = (bytes[i].toInt() and 0xFF) shl 16
      sb.append(B64_CHARS[(v ushr 18) and 63])
      sb.append(B64_CHARS[(v ushr 12) and 63])
      sb.append("==")
    }
    2 -> {
      val v = ((bytes[i].toInt() and 0xFF) shl 16) or
          ((bytes[i + 1].toInt() and 0xFF) shl 8)
      sb.append(B64_CHARS[(v ushr 18) and 63])
      sb.append(B64_CHARS[(v ushr 12) and 63])
      sb.append(B64_CHARS[(v ushr 6) and 63])
      sb.append('=')
    }
  }
  return sb.toString()
}

fun b64Decode(text: String): String {
  val out = ByteArrayOutputStream()
  var acc = 0
  var bits = 0
  for (c in text) {
    if (c == '=' || c == '\n' || c == '\r') continue
    val v = B64_CHARS.indexOf(c)
    if (v < 0) continue
    acc = (acc shl 6) or v
    bits += 6
    if (bits >= 8) {
      bits -= 8
      out.write((acc ushr bits) and 0xFF)
    }
  }
  return String(out.toByteArray(), Charsets.UTF_8)
}

fun hex(bytes: ByteArray): String {
  val digits = "0123456789abcdef"
  val sb = StringBuilder(bytes.size * 2)
  for (b in bytes) {
    val v = b.toInt() and 0xFF
    sb.append(digits[v ushr 4])
    sb.append(digits[v and 15])
  }
  return sb.toString()
}

fun randomHex(bytes: Int): String {
  val buf = ByteArray(bytes)
  SecureRandom().nextBytes(buf)
  return hex(buf)
}

fun hmacSha256Hex(key: String, message: String): String {
  val mac = Mac.getInstance("HmacSHA256")
  mac.init(SecretKeySpec(key.toByteArray(Charsets.UTF_8), "HmacSHA256"))
  return hex(mac.doFinal(message.toByteArray(Charsets.UTF_8)))
}
