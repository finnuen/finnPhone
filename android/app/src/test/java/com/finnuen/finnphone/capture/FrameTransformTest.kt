package com.finnuen.finnphone.capture

import org.junit.Assert.assertEquals
import org.junit.Test

// The camera shader shows ST(Crop(R(p))). The property that matters is not any
// single matrix but what the whole thing does to the shown picture, and that
// holds whatever SurfaceTexture's transform happens to be - so these tests run
// it with the matrix a real phone reported.
class FrameTransformTest {
  // Logged from the phone's front camera: a 90 degree turn plus a reflection.
  private val st = floatArrayOf(
      0f, -1f, 0f, 0f,
      -1f, 0f, 0f, 0f,
      0f, 0f, 1f, 0f,
      1f, 1f, 0f, 1f)

  // The picture as the window shows it, at normalized point (x, y), y down from
  // the top. Texcoord t runs the other way, which is why it is 1 - y here.
  private fun shown(x: Float, y: Float, quarter: Int = 0, cropX: Float = 1f,
                    cropY: Float = 1f): Float {
    val m = multiplyMat4(st, multiplyMat4(centerCropMatrix(cropX, cropY),
                                         quarterTurnMatrix(quarter)))
    val (u, v) = applyMat4(m, x, 1f - y)
    return reference(u, v)
  }

  // A smooth asymmetric surface, so a wrong axis or a lost translation shows.
  private fun reference(u: Float, v: Float): Float = u * 10f + v

  @Test
  fun oneQuarterTurnShowsThePictureTurnedClockwise() {
    val n = 8
    for (quarter in 1..3) {
      for (i in 0 until n) {
        for (j in 0 until n) {
          val x = (i + 0.5f) / n
          val y = (j + 0.5f) / n
          val before = when (quarter) {
            1 -> shown(y, 1f - x)
            2 -> shown(1f - x, 1f - y)
            else -> shown(1f - y, x)
          }
          assertEquals(
              "quarter $quarter at ($x,$y)",
              before, shown(x, y, quarter), 1e-3f)
        }
      }
    }
  }

  @Test
  fun cropKeepsTheMiddleOfThePicture() {
    val n = 8
    val crop = 0.5f
    val inset = (1f - crop) / 2f
    for (i in 0 until n) {
      for (j in 0 until n) {
        val x = (i + 0.5f) / n
        val y = (j + 0.5f) / n
        assertEquals(
            "crop at ($x,$y)",
            shown(inset + crop * x, inset + crop * y),
            shown(x, y, cropX = crop, cropY = crop),
            1e-3f)
      }
    }
  }

  @Test
  fun aQuarterTurnAndACropStillFillTheWholeRange() {
    // Every sample of the shown picture must land inside the camera buffer:
    // a lost translation samples outside it and clamps to an edge.
    val m = multiplyMat4(st, multiplyMat4(centerCropMatrix(0.5f, 0.5f),
                                         quarterTurnMatrix(1)))
    for (i in 0..8) {
      for (j in 0..8) {
        val (u, v) = applyMat4(m, i / 8f, j / 8f)
        assertEquals(true, u in -0.001f..1.001f && v in -0.001f..1.001f)
      }
    }
  }
}
