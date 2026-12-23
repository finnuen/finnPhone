package com.finnuen.finnphone.net

import java.io.ByteArrayOutputStream
import java.io.InputStream

// Reads LF-terminated lines and raw byte runs from one stream, in order.
//
// BufferedReader cannot do this: it reads ahead into its own buffer, so the
// bytes after a FILE line would be swallowed by the line reader and never
// reach the file. This class keeps the leftovers in one place instead, and
// every read - line or bytes - goes through it.
class LineReader(private val input: InputStream) {
  private val buffer = ByteArray(64 * 1024)
  private var start = 0
  private var end = 0

  // One line without its LF (and without a trailing CR), or null at the end
  // of the stream. Protocol lines are ASCII, but the bytes are decoded whole
  // anyway so a split multi-byte character could never be mangled.
  fun readLine(): String? {
    val line = ByteArrayOutputStream()
    while (true) {
      if (start == end && !fill()) {
        if (line.size() == 0) return null
        return trim(decode(line))
      }
      var i = start
      while (i < end && buffer[i] != LF) i++
      if (i < end) {
        line.write(buffer, start, i - start)
        start = i + 1
        return trim(decode(line))
      }
      line.write(buffer, start, end - start)
      start = end
    }
  }

  // Exactly n bytes, continuing where the last line stopped - the payload of a
  // FILE line arrives here. False when the stream ends first.
  fun readExact(dst: ByteArray, offset: Int, n: Int): Boolean {
    var got = 0
    while (got < n) {
      if (start == end && !fill()) return false
      val take = minOf(end - start, n - got)
      System.arraycopy(buffer, start, dst, offset + got, take)
      start += take
      got += take
    }
    return true
  }

  private fun fill(): Boolean {
    start = 0
    end = input.read(buffer)
    if (end <= 0) {
      end = 0
      return false
    }
    return true
  }

  private fun decode(line: ByteArrayOutputStream): String =
      String(line.toByteArray(), Charsets.UTF_8)

  private fun trim(line: String): String =
      if (line.endsWith("\r")) line.dropLast(1) else line

  private companion object {
    const val LF: Byte = '\n'.code.toByte()
  }
}
