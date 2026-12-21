package com.finnuen.finnphone.capture

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Test

// The shader samples at ST(R(p)), where ST is the SurfaceTexture transform.
// For a camera with no crop ST is the flip (s, 1 - t) - the transform that
// makes the identity rotation display the picture correctly, which is the
// calibration these tests start from. So a rotation of N degrees must display
// the reference picture turned N degrees clockwise.
class RotationMathTest {
  private val st = floatArrayOf(
      1f, 0f, 0f, 0f,
      0f, -1f, 0f, 0f,
      0f, 0f, 1f, 0f,
      0f, 1f, 0f, 1f)

  @Test
  fun zeroIsTheIdentity() {
    assertArrayEquals(
        floatArrayOf(
            1f, 0f, 0f, 0f,
            0f, 1f, 0f, 0f,
            0f, 0f, 1f, 0f,
            0f, 0f, 0f, 1f),
        cameraRotationMatrix(0), 0f)
  }

  @Test
  fun fourQuarterTurnsComeBackToStart() {
    val corners = listOf(0f to 0f, 1f to 0f, 1f to 1f, 0f to 1f)
    for ((x, y) in corners) {
      var p = x to y
      repeat(4) { p = applyMat4(cameraRotationMatrix(90), p.first, p.second) }
      assertEquals(x, p.first, 1e-5f)
      assertEquals(y, p.second, 1e-5f)
    }
  }

  @Test
  fun eachRotationDisplaysTheReferenceTurnedClockwise() {
    val n = 8
    for (degrees in listOf(0, 90, 180, 270)) {
      val shown = displayed(degrees, n)
      val expected = turnedClockwise(degrees, n)
      for (y in 0 until n) {
        for (x in 0 until n) {
          assertEquals(
              "rotation $degrees at ($x,$y)",
              expected[y][x], shown[y][x], 1e-3f)
        }
      }
    }
  }

  // What the shader puts on the encoder surface, pixel by pixel. Texcoord
  // (s, t) has t running up the GL viewport, which is the picture's down.
  private fun displayed(degrees: Int, n: Int): Array<FloatArray> {
    val rotation = cameraRotationMatrix(degrees)
    val combined = multiplyMat4(st, rotation)
    return Array(n) { py ->
      FloatArray(n) { px ->
        val x = (px + 0.5f) / n
        val y = (py + 0.5f) / n
        val (u, v) = applyMat4(combined, x, 1f - y)
        reference(u, v)
      }
    }
  }

  // The reference picture, a smooth asymmetric surface: u across, v down.
  private fun reference(u: Float, v: Float): Float = u * 10f + v

  // The same picture rotated clockwise on screen: output (x, y) takes the
  // pixel that a clockwise turn moves there.
  private fun turnedClockwise(degrees: Int, n: Int): Array<FloatArray> {
    return Array(n) { py ->
      FloatArray(n) { px ->
        val x = (px + 0.5f) / n
        val y = (py + 0.5f) / n
        val (u, v) = when (degrees % 360) {
          90 -> y to (1f - x)
          180 -> (1f - x) to (1f - y)
          270 -> (1f - y) to x
          else -> x to y
        }
        reference(u, v)
      }
    }
  }
}
