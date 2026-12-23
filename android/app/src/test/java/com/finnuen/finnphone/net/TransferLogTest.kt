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
  }

  @Test
  fun aNameWithTheSeparatorSurvives() {
    val entry = TransferLog.Entry(1, false, "weird|name\nwith lines", 7, false)
    assertEquals(entry, TransferLog.parse(TransferLog.format(entry)))
  }

  @Test
  fun brokenLinesAreIgnored() {
    assertNull(TransferLog.parse(""))
    assertNull(TransferLog.parse("1|s|abc"))
    assertNull(TransferLog.parse("notanumber|s|abc|1|1"))
    assertNull(TransferLog.parse("1|s|abc|notanumber|1"))
  }
}
