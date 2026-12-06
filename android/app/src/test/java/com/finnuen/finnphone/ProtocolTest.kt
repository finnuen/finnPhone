package com.finnuen.finnphone

import com.finnuen.finnphone.net.b64Decode
import com.finnuen.finnphone.net.b64Encode
import com.finnuen.finnphone.net.hex
import com.finnuen.finnphone.net.hmacSha256Hex
import com.finnuen.finnphone.net.parseAnnouncement
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class ProtocolTest {
  @Test
  fun base64RoundTripsUtf8() {
    val text = "finnPhone \u2713 test"
    assertEquals(text, b64Decode(b64Encode(text)))
  }

  @Test
  fun base64MatchesKnownValues() {
    assertEquals("", b64Encode(""))
    assertEquals("Zg==", b64Encode("f"))
    assertEquals("Zm8=", b64Encode("fo"))
    assertEquals("Zm9v", b64Encode("foo"))
  }

  @Test
  fun hexIsLowercaseAndPadded() {
    assertEquals("00ff0a", hex(byteArrayOf(0, -1, 10)))
  }

  @Test
  fun hmacMatchesPublishedVector() {
    assertEquals(
        "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8",
        hmacSha256Hex("key", "The quick brown fox jumps over the lazy dog"))
  }

  @Test
  fun parsesOurAnnouncement() {
    val line = "FINNPHONE 1 " + b64Encode("DESKTOP-9") + " 5321 1"
    val parsed = parseAnnouncement(line)
    assertEquals("DESKTOP-9", parsed?.name)
    assertEquals(5321, parsed?.port)
  }

  @Test
  fun ignoresForeignPackets() {
    assertNull(parseAnnouncement("NOTFINNPHONE 1 abc 5321 1"))
    assertNull(parseAnnouncement("FINNPHONE 2 abc 5321 1"))
    assertNull(parseAnnouncement("FINNPHONE 1 abc notaport 1"))
    assertNull(parseAnnouncement(""))
  }
}
