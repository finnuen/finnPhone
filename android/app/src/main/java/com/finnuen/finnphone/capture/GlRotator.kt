package com.finnuen.finnphone.capture

import android.graphics.SurfaceTexture
import android.opengl.EGL14
import android.opengl.EGLConfig
import android.opengl.EGLContext
import android.opengl.EGLDisplay
import android.opengl.EGLExt
import android.opengl.EGLSurface
import android.opengl.GLES11Ext
import android.opengl.GLES20
import android.os.Handler
import android.os.HandlerThread
import android.util.Log
import android.view.Surface
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.FloatBuffer
import java.util.Locale

// Draws the camera's external texture into the encoder's input surface.
//
// The rotation is not done here: SurfaceTexture's own transform matrix already
// turns the camera buffer upright for the current display orientation (it is
// the same matrix the camera preview uses), so applying it is all that is
// needed. The encoder's width and height are chosen from the rotated size
// instead, which keeps the aspect ratio exact.
//
// Everything OpenGL runs on one thread it owns: the EGL context is current
// only there, so the texture, the SurfaceTexture and every draw happen on it.
class GlRotator(
    private val output: Surface,
    private val outWidth: Int,
    private val outHeight: Int,
    private val bufferWidth: Int,
    private val bufferHeight: Int,
    private val cropScaleX: Float,
    private val cropScaleY: Float,
    quarterTurns: Int,
) {
  private val lock = Object()
  private var ready = false
  private var thread: HandlerThread? = null
  private var handler: Handler? = null

  private var display: EGLDisplay = EGL14.EGL_NO_DISPLAY
  private var context: EGLContext = EGL14.EGL_NO_CONTEXT
  private var eglSurface: EGLSurface = EGL14.EGL_NO_SURFACE
  private var program = 0
  private var texture = 0
  private var matrixHandle = 0
  private var samplerHandle = 0
  private var surfaceTexture: SurfaceTexture? = null
  private var cameraSurface: Surface? = null
  private var loggedMatrix = false

  private val frameMatrix = FloatArray(16)

  // What the user asked for on top of SurfaceTexture's transform: a centered
  // crop and quarter turns. Constant for the life of this object.
  private val fixed = multiplyMat4(
      centerCropMatrix(cropScaleX, cropScaleY), quarterTurnMatrix(quarterTurns))

  // The Surface the camera writes into. Valid after start() succeeds.
  val inputSurface: Surface? get() = cameraSurface

  fun start(): Boolean {
    thread = HandlerThread("finnPhoneGl").apply { start() }
    handler = Handler(thread!!.looper)
    synchronized(lock) {
      handler!!.post { setup() }
      try {
        lock.wait(4000)
      } catch (_: InterruptedException) {
      }
    }
    return ready
  }

  fun stop() {
    val h = handler
    if (h != null) {
      val done = Object()
      h.post {
        teardown()
        synchronized(done) { done.notifyAll() }
      }
      synchronized(done) {
        try {
          done.wait(2000)
        } catch (_: InterruptedException) {
        }
      }
    }
    thread?.quitSafely()
    try {
      thread?.join(1000)
    } catch (_: InterruptedException) {
    }
    thread = null
    handler = null
  }

  private fun setup() {
    try {
      setupEgl()
      setupProgram()
      texture = createTexture()
      val st = SurfaceTexture(texture)
      st.setDefaultBufferSize(bufferWidth, bufferHeight)
      st.setOnFrameAvailableListener({ draw() }, handler)
      surfaceTexture = st
      cameraSurface = Surface(st)
      ready = true
    } catch (e: Exception) {
      Log.w("finnPhone", "camera GL: ${e.message}")
      teardown()
    } finally {
      synchronized(lock) { lock.notifyAll() }
    }
  }

  private fun setupEgl() {
    display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY)
    if (display == EGL14.EGL_NO_DISPLAY) throw RuntimeException("no EGL display")
    val version = IntArray(2)
    if (!EGL14.eglInitialize(display, version, 0, version, 1)) {
      throw RuntimeException("eglInitialize failed")
    }
    val attribs = intArrayOf(
        EGL14.EGL_RED_SIZE, 8,
        EGL14.EGL_GREEN_SIZE, 8,
        EGL14.EGL_BLUE_SIZE, 8,
        EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT,
        // Without this the buffers behind a MediaCodec input surface are
        // allocated for display, not for the encoder, and the encoder rejects
        // the first frame ("EglImage dataspace changed" then UNKNOWN_ERROR).
        EGLExt.EGL_RECORDABLE_ANDROID, 1,
        EGL14.EGL_NONE)
    val configs = arrayOfNulls<EGLConfig>(1)
    val count = IntArray(1)
    if (!EGL14.eglChooseConfig(display, attribs, 0, configs, 0, 1, count, 0) ||
        count[0] == 0 || configs[0] == null) {
      throw RuntimeException("no EGL config")
    }
    context = EGL14.eglCreateContext(
        display, configs[0], EGL14.EGL_NO_CONTEXT,
        intArrayOf(EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE), 0)
    if (context == EGL14.EGL_NO_CONTEXT) throw RuntimeException("eglCreateContext failed")
    eglSurface = EGL14.eglCreateWindowSurface(
        display, configs[0], output, intArrayOf(EGL14.EGL_NONE), 0)
    if (eglSurface == EGL14.EGL_NO_SURFACE) throw RuntimeException("eglCreateWindowSurface failed")
    if (!EGL14.eglMakeCurrent(display, eglSurface, eglSurface, context)) {
      throw RuntimeException("eglMakeCurrent failed")
    }
  }

  private fun setupProgram() {
    val vertex = compile(GLES20.GL_VERTEX_SHADER, """
      attribute vec4 aPosition;
      attribute vec4 aTexCoord;
      uniform mat4 uTexMatrix;
      varying vec2 vTexCoord;
      void main() {
        gl_Position = aPosition;
        vTexCoord = (uTexMatrix * aTexCoord).xy;
      }
    """.trimIndent())
    val fragment = compile(GLES20.GL_FRAGMENT_SHADER, """
      #extension GL_OES_EGL_image_external : require
      precision mediump float;
      varying vec2 vTexCoord;
      uniform samplerExternalOES uTexture;
      void main() {
        gl_FragColor = texture2D(uTexture, vTexCoord);
      }
    """.trimIndent())
    program = GLES20.glCreateProgram()
    GLES20.glAttachShader(program, vertex)
    GLES20.glAttachShader(program, fragment)
    GLES20.glBindAttribLocation(program, 0, "aPosition")
    GLES20.glBindAttribLocation(program, 1, "aTexCoord")
    GLES20.glLinkProgram(program)
    val status = IntArray(1)
    GLES20.glGetProgramiv(program, GLES20.GL_LINK_STATUS, status, 0)
    if (status[0] != GLES20.GL_TRUE) {
      throw RuntimeException("shader link: " + GLES20.glGetProgramInfoLog(program))
    }
    GLES20.glDeleteShader(vertex)
    GLES20.glDeleteShader(fragment)
    matrixHandle = GLES20.glGetUniformLocation(program, "uTexMatrix")
    samplerHandle = GLES20.glGetUniformLocation(program, "uTexture")
  }

  private fun compile(type: Int, source: String): Int {
    val shader = GLES20.glCreateShader(type)
    GLES20.glShaderSource(shader, source)
    GLES20.glCompileShader(shader)
    val status = IntArray(1)
    GLES20.glGetShaderiv(shader, GLES20.GL_COMPILE_STATUS, status, 0)
    if (status[0] != GLES20.GL_TRUE) {
      val log = GLES20.glGetShaderInfoLog(shader)
      GLES20.glDeleteShader(shader)
      throw RuntimeException("shader compile: $log")
    }
    return shader
  }

  private fun createTexture(): Int {
    val ids = IntArray(1)
    GLES20.glGenTextures(1, ids, 0)
    GLES20.glBindTexture(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, ids[0])
    GLES20.glTexParameteri(
        GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_LINEAR)
    GLES20.glTexParameteri(
        GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_LINEAR)
    GLES20.glTexParameteri(
        GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_WRAP_S, GLES20.GL_CLAMP_TO_EDGE)
    GLES20.glTexParameteri(
        GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_WRAP_T, GLES20.GL_CLAMP_TO_EDGE)
    return ids[0]
  }

  private fun draw() {
    val st = surfaceTexture ?: return
    if (display == EGL14.EGL_NO_DISPLAY) return
    try {
      st.updateTexImage()
      st.getTransformMatrix(frameMatrix)
      val matrix = multiplyMat4(frameMatrix, fixed)
      if (!loggedMatrix) {
        loggedMatrix = true
        // Once per session: the transform the framework gives, next to the
        // sizes. A scale here that is not 1 would show as a stretched picture.
        val shown = matrix.joinToString(",") { String.format(Locale.US, "%.3f", it) }
        Log.i(
            "finnPhone",
            "camera matrix [$shown] buffer ${bufferWidth}x$bufferHeight out ${outWidth}x$outHeight")
      }

      GLES20.glViewport(0, 0, outWidth, outHeight)
      GLES20.glClearColor(0f, 0f, 0f, 1f)
      GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT)
      GLES20.glUseProgram(program)
      GLES20.glActiveTexture(GLES20.GL_TEXTURE0)
      GLES20.glBindTexture(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, texture)
      GLES20.glUniform1i(samplerHandle, 0)
      GLES20.glUniformMatrix4fv(matrixHandle, 1, false, matrix, 0)

      quadBuffer.position(0)
      GLES20.glVertexAttribPointer(0, 2, GLES20.GL_FLOAT, false, 0, quadBuffer)
      GLES20.glEnableVertexAttribArray(0)
      texBuffer.position(0)
      GLES20.glVertexAttribPointer(1, 2, GLES20.GL_FLOAT, false, 0, texBuffer)
      GLES20.glEnableVertexAttribArray(1)
      GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4)
      GLES20.glDisableVertexAttribArray(0)
      GLES20.glDisableVertexAttribArray(1)

      EGLExt.eglPresentationTimeANDROID(display, eglSurface, st.timestamp)
      if (!EGL14.eglSwapBuffers(display, eglSurface)) {
        Log.w("finnPhone", "camera GL: eglSwapBuffers failed")
      }
    } catch (e: Exception) {
      Log.w("finnPhone", "camera GL draw: ${e.message}")
    }
  }

  private fun teardown() {
    surfaceTexture?.setOnFrameAvailableListener(null)
    surfaceTexture?.release()
    surfaceTexture = null
    cameraSurface?.release()
    cameraSurface = null
    if (program != 0) {
      GLES20.glDeleteProgram(program)
      program = 0
    }
    if (texture != 0) {
      GLES20.glDeleteTextures(1, intArrayOf(texture), 0)
      texture = 0
    }
    if (display != EGL14.EGL_NO_DISPLAY) {
      EGL14.eglMakeCurrent(
          display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT)
      if (eglSurface != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(display, eglSurface)
      if (context != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(display, context)
      EGL14.eglReleaseThread()
      EGL14.eglTerminate(display)
    }
    eglSurface = EGL14.EGL_NO_SURFACE
    context = EGL14.EGL_NO_CONTEXT
    display = EGL14.EGL_NO_DISPLAY
  }

  private companion object {
    val quadBuffer: FloatBuffer = floats(-1f, -1f, 1f, -1f, -1f, 1f, 1f, 1f)
    val texBuffer: FloatBuffer = floats(0f, 0f, 1f, 0f, 0f, 1f, 1f, 1f)

    fun floats(vararg values: Float): FloatBuffer {
      val b = ByteBuffer.allocateDirect(values.size * 4).order(ByteOrder.nativeOrder())
          .asFloatBuffer()
      b.put(values).position(0)
      return b
    }
  }
}
