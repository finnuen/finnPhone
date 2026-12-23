package com.finnuen.finnphone.net

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayInputStream

// The reader is the one thing standing between a FILE line and a corrupt
// stream: a line reader that buffers ahead would eat the file's first bytes.
class LineReaderTest {
  @Test
  fun linesAndPayloadKeepTheirOrder() {
    val reader = LineReader(ByteArrayInputStream("FILE abc 3\nxyz PING\n".toByteArray()))
    assertEquals("FILE abc 3", reader.readLine())
    val payload = ByteArray(3)
    assertTrue(reader.readExact(payload, 0, 3))
    assertEquals("xyz", String(payload))
    assertEquals(" PING", reader.readLine())
    assertNull(reader.readLine())
  }

  @Test
  fun aPayloadMayContainNewlines() {
    val reader = LineReader(ByteArrayInputStream("FILE a 5\nab\ncdPING\n".toByteArray()))
    assertEquals("FILE a 5", reader.readLine())
    val payload = ByteArray(5)
    assertTrue(reader.readExact(payload, 0, 5))
    assertEquals("ab\ncd", String(payload))
    assertEquals("PING", reader.readLine())
  }

  @Test
  fun aPayloadLongerThanTheBufferSurvives() {
    val size = 200 * 1024
    val body = ByteArray(size) { (it % 251).toByte() }
    val stream = ByteArrayInputStream("FILE big $size\n".toByteArray() + body + "PING\n".toByteArray())
    val reader = LineReader(stream)
    assertEquals("FILE big $size", reader.readLine())
    val payload = ByteArray(size)
    assertTrue(reader.readExact(payload, 0, size))
    assertTrue(payload.contentEquals(body))
    assertEquals("PING", reader.readLine())
  }

  @Test
  fun aTruncatedPayloadIsReported() {
    val reader = LineReader(ByteArrayInputStream("FILE a 10\nshort".toByteArray()))
    reader.readLine()
    assertFalse(reader.readExact(ByteArray(10), 0, 10))
  }

  @Test
  fun aTrailingCarriageReturnIsDropped() {
    val reader = LineReader(ByteArrayInputStream("PING\r\n".toByteArray()))
    assertEquals("PING", reader.readLine())
  }

  @Test
  fun pathsCannotClimbOutOfTheFolder() {
    assertEquals("a/b/c.txt", FileTransfer.safePath("a/b/c.txt"))
    assertEquals("a/b/c.txt", FileTransfer.safePath("a\\b\\c.txt"))
    assertEquals("a/b", FileTransfer.safePath("a/../../b"))
    assertNull(FileTransfer.safePath(".."))
    assertNull(FileTransfer.safePath("../.."))
    assertNull(FileTransfer.safePath(""))
    assertEquals("a", FileTransfer.safePath("/a/"))
  }
}
