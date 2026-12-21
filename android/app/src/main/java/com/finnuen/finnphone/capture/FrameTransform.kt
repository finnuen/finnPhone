package com.finnuen.finnphone.capture

// The matrices the camera shader samples with: SurfaceTexture's own transform,
// a centred crop and the user's quarter turns. Kept apart from GlRotator so a
// plain JVM test can check the composition without a device or a GL context.

// Maps a point of the shown picture back to where it sits before the turn:
// the inverse of rotating the image clockwise by [quarter] quarter turns.
fun quarterTurnMatrix(quarter: Int): FloatArray {
  val m = FloatArray(16)
  m[10] = 1f
  m[15] = 1f
  when (((quarter % 4) + 4) % 4) {
    1 -> {  // sample = (1 - y, x)
      m[0] = 0f; m[1] = 1f
      m[4] = -1f; m[5] = 0f
      m[12] = 1f
    }
    2 -> {  // sample = (1 - x, 1 - y)
      m[0] = -1f; m[5] = -1f
      m[12] = 1f; m[13] = 1f
    }
    3 -> {  // sample = (y, 1 - x)
      m[0] = 0f; m[1] = -1f
      m[4] = 1f; m[5] = 0f
      m[13] = 1f
    }
    else -> {
      m[0] = 1f; m[5] = 1f
    }
  }
  return m
}

// Keeps the middle [scaleX] x [scaleY] of the picture.
fun centerCropMatrix(scaleX: Float, scaleY: Float): FloatArray {
  val m = FloatArray(16)
  m[10] = 1f
  m[15] = 1f
  m[0] = scaleX
  m[5] = scaleY
  m[12] = (1f - scaleX) / 2f
  m[13] = (1f - scaleY) / 2f
  return m
}

// Column-major 4x4 multiply, the layout glUniformMatrix4fv expects: the result
// applies b first, then a.
fun multiplyMat4(a: FloatArray, b: FloatArray): FloatArray {
  val out = FloatArray(16)
  for (col in 0..3) {
    for (row in 0..3) {
      var sum = 0f
      for (k in 0..3) sum += a[k * 4 + row] * b[col * 4 + k]
      out[col * 4 + row] = sum
    }
  }
  return out
}

// Applies a column-major 4x4 to (x, y), the only components anything here uses.
fun applyMat4(m: FloatArray, x: Float, y: Float): Pair<Float, Float> {
  val outX = m[0] * x + m[4] * y + m[12]
  val outY = m[1] * x + m[5] * y + m[13]
  return outX to outY
}
