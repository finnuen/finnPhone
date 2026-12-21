package com.finnuen.finnphone.capture

// Pure matrix helpers for the camera's OpenGL rotation. They live here, apart
// from GlRotator, so a plain JVM test can check them without a device or a GL
// context.

// Maps a point of the upright picture back to where it sits in the camera
// buffer: the inverse of rotating the image clockwise by [degrees]. This is
// what the fragment shader samples with, after the SurfaceTexture's own
// transform.
fun cameraRotationMatrix(degrees: Int): FloatArray {
  val m = FloatArray(16)
  m[10] = 1f
  m[15] = 1f
  when (degrees % 360) {
    90 -> {  // sample = (1 - y, x)
      m[0] = 0f; m[1] = 1f
      m[4] = -1f; m[5] = 0f
      m[12] = 1f
    }
    180 -> {  // sample = (1 - x, 1 - y)
      m[0] = -1f; m[5] = -1f
      m[12] = 1f; m[13] = 1f
    }
    270 -> {  // sample = (y, 1 - x)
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
