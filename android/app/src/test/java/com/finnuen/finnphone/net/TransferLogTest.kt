package com.finnuen.finnphone.net

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

// The history is one line per file in a text file, so the line format is the
// only thing that has to survive a restart.
class TransferLogTest {
  @Test
  fun entriesRoundTripThroughTheFileFormat() {
    val entry = TransferLog.Entry(1766000000000, true, "photo 1.jpg", 123456, true)
    assertEquals(entry, TransferLog.parse(TransferLog.format(entry)))
    val repeated = TransferLog.Entry(1766000000000, false, "plan.md", 1500, true, 5)
    assertEquals(repeated, TransferLog.parse(TransferLog.format(repeated)))
  }

  @Test
  fun aLineFromBeforeTheCountExistedReadsAsOne() {
    val entry = TransferLog.parse("1766000000000|e|${b64Encode("a.txt")}|12|1")
    assertEquals(1, entry?.count)
  }

  @Test
  fun aRepeatedFileBecomesOneRowWithACount() {
    TransferLog.clear()
    TransferLog.record(sent = false, name = "plan.md", bytes = 100, ok = true)
    TransferLog.record(sent = false, name = "plan.md", bytes = 200, ok = true)
    TransferLog.record(sent = true, name = "plan.md", bytes = 50, ok = true)
    val list = TransferLog.entries.value
    assertEquals(2, list.size)
    val received = list.first { !it.sent }
    assertEquals(2, received.count)
    assertEquals(200L, received.bytes)
    TransferLog.clear()
  }

  @Test
  fun aNameWithTheSeparatorSurvives() {
    val entry = TransferLog.Entry(1, false, "weird|name\nwith lines", 7, false)
    assertEquals(entry, TransferLog.parse(TransferLog.format(entry)))
  }

  @Test
  fun linesWrittenBeforeMergingAreFoldedOnLoad() {
    val older = TransferLog.Entry(1000, false, "plan.md", 10, true, 1)
    val newer = TransferLog.Entry(2000, false, "plan.md", 20, true, 1)
    val sent = TransferLog.Entry(1500, true, "plan.md", 30, true, 1)
    val merged = TransferLog.merge(listOf(newer, older, sent))
    assertEquals(2, merged.size)
    assertEquals(TransferLog.Entry(2000, false, "plan.md", 20, true, 2), merged[0])
    assertEquals(sent, merged[1])
  }

  @Test
  fun brokenLinesAreIgnored() {
    assertNull(TransferLog.parse(""))
    assertNull(TransferLog.parse("1|s|abc"))
    assertNull(TransferLog.parse("notanumber|s|abc|1|1"))
    assertNull(TransferLog.parse("1|s|abc|notanumber|1"))
  }
}
