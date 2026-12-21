package com.finnuen.finnphone.capture

import com.finnuen.finnphone.data.Settings
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow

// One place that decides how the camera picture is framed, shared by the
// phone's buttons and the commands the computer sends over the control link.
// CameraService watches it: a zoom change is applied to the running session,
// a change of lens, rotation or crop restarts the capture with new dimensions.
object CameraControl {
  // CameraCharacteristics.LENS_FACING_BACK and LENS_FACING_FRONT are 0 and 1.
  const val LENS_BACK = 0
  const val LENS_FRONT = 1

  data class State(
      val lens: Int,
      val rotation: Int,  // quarter turns clockwise, 0..3
      val crop: Int,      // index into cropNames
      val zoom: Float,
  )

  val cropNames = listOf("Full", "16:9", "1:1", "4:3")

  // Filled in by the capture once the camera is open; the slider reads it.
  val maxZoom = MutableStateFlow(1f)

  private val _state = MutableStateFlow(
      State(
          lens = Settings.cameraFacing,
          rotation = Settings.cameraRotation,
          crop = Settings.cameraCrop,
          zoom = 1f))
  val state: StateFlow<State> = _state

  fun flipLens() = update {
    it.copy(lens = if (it.lens == LENS_FRONT) LENS_BACK else LENS_FRONT)
  }

  fun rotate() = update { it.copy(rotation = (it.rotation + 1) % 4) }

  fun cycleCrop() = update { it.copy(crop = (it.crop + 1) % cropNames.size) }

  // Not clamped to maxZoom here: the maximum is only known once a lens is
  // open, and a zoom set before that (or from the computer) must survive until
  // the capture can apply it. CameraCapture clamps what it applies.
  fun setZoom(ratio: Float) = update { it.copy(zoom = ratio.coerceAtLeast(1f)) }

  fun zoomIn() = setZoom(_state.value.zoom * 1.25f)
  fun zoomOut() = setZoom(_state.value.zoom / 1.25f)
  fun zoomReset() = setZoom(1f)

  private fun update(change: (State) -> State) {
    val next = change(_state.value)
    _state.value = next
    Settings.cameraFacing = next.lens
    Settings.cameraRotation = next.rotation
    Settings.cameraCrop = next.crop
  }
}
