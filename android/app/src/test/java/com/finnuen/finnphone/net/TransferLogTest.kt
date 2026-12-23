package com.finnuen.finnphone.net

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

// The history is one line per transfer in a text file, so the line format is
// the only thing that has to survive a restart.
class TransferLogTest {
  @Test
  fun entriesRoundTripThroughTheFileFormat() {
    val entry = TransferLog.Entry(1766000000000, true, "photo 1.jpg", 123456, true)
    assertEquals(entry, TransferLog.parse(TransferLog.format(entry)))
  }

  @Test
  fun aNameWithTheSeparatorSurvives() {
    val entry = TransferLog.Entry(1, false, "weird|name\nwith lines", 7, false)
    assertEquals(entry, TransferLog.parse(TransferLog.format(entry)))
  }

  @Test
  fun theSameFileTwiceIsTwoRows() {
    TransferLog.clear()
    TransferLog.record(sent = false, name = "plan.md", bytes = 100, ok = true)
    TransferLog.record(sent = false, name = "plan.md", bytes = 200, ok = true)
    val list = TransferLog.entries.value
    assertEquals(2, list.size)
    assertEquals(200L, list[0].bytes)
    assertEquals(100L, list[1].bytes)
    TransferLog.clear()
  }

  @Test
  fun aCountedLineFrom18ComesBackAsThatManyRows() {
    val line = "1766000000000|e|${b64Encode("plan.md")}|12|1|3"
    assertEquals(3, TransferLog.rows(line).size)
    assertEquals(1, TransferLog.rows("1766000000000|e|${b64Encode("plan.md")}|12|1").size)
  }

  @Test
  fun brokenLinesAreIgnored() {
    assertNull(TransferLog.parse(""))
    assertNull(TransferLog.parse("1|s|abc"))
    assertNull(TransferLog.parse("notanumber|s|abc|1|1"))
    assertNull(TransferLog.parse("1|s|abc|notanumber|1"))
  }
}
