package com.finnuen.finnphone.service

import android.accessibilityservice.AccessibilityService
import android.accessibilityservice.GestureDescription
import android.graphics.Path
import android.graphics.PointF
import android.os.Bundle
import android.util.Log
import android.view.Display
import android.view.accessibility.AccessibilityEvent
import android.view.accessibility.AccessibilityNodeInfo
import kotlinx.coroutines.flow.MutableStateFlow

// Turns the computer's mouse and keyboard into real touch gestures. This is the
// only way to drive another app without root or a cable-side helper, and it is
// why the phone asks for the accessibility permission.
class ControlService : AccessibilityService() {
  companion object {
    private const val TAG = "finnPhone"

    // The control connection lives in another object, so the service hands
    // itself over through this.
    @Volatile
    private var current: ControlService? = null

    val enabled = MutableStateFlow(false)

    fun isEnabled(): Boolean = current != null

    // The setting, not the binding: Android owns this switch, and reading it
    // back is the only way to say "on" that survives a process restart.
    fun isEnabledIn(context: android.content.Context): Boolean {
      val value = android.provider.Settings.Secure.getString(
          context.contentResolver,
          android.provider.Settings.Secure.ENABLED_ACCESSIBILITY_SERVICES) ?: return false
      val full = context.packageName + "/" + ControlService::class.java.name
      val short = context.packageName + "/.service.ControlService"
      return value.split(':').any { it.equals(full, true) || it.equals(short, true) }
    }

    fun tap(fx: Float, fy: Float): Boolean = current?.doTap(fx, fy) ?: false

    fun swipe(x1: Float, y1: Float, x2: Float, y2: Float, ms: Long): Boolean =
        current?.doSwipe(x1, y1, x2, y2, ms) ?: false

    fun scroll(fx: Float, fy: Float, amount: Float): Boolean =
        current?.doScroll(fx, fy, amount) ?: false

    fun key(name: String): Boolean = current?.doKey(name) ?: false

    fun text(value: String): Boolean = current?.doText(value) ?: false

    // What the phone's focused field holds. An app may not read the clipboard
    // in the background on Android 10+, so this is the honest version of
    // "copy from the phone".
    fun copyFocusedText(): String? = current?.focusedText()
  }

  override fun onServiceConnected() {
    super.onServiceConnected()
    current = this
    enabled.value = true
    Log.i(TAG, "control service connected")
  }

  override fun onDestroy() {
    current = null
    enabled.value = false
    Log.i(TAG, "control service destroyed")
    super.onDestroy()
  }

  override fun onUnbind(intent: android.content.Intent?): Boolean {
    current = null
    enabled.value = false
    return super.onUnbind(intent)
  }

  override fun onAccessibilityEvent(event: AccessibilityEvent?) {
    // Nothing is read from the screen; the service only injects.
  }

  override fun onInterrupt() {}

  private var screenWidth = 0
  private var screenHeight = 0
  private var loggedPoints = 0

  private fun point(fx: Float, fy: Float): PointF {
    val display = getSystemService(DisplayManagerHolder::class.java)
    val metrics = android.util.DisplayMetrics()
    @Suppress("DEPRECATION")
    display.getDisplay(Display.DEFAULT_DISPLAY).getRealMetrics(metrics)
    screenWidth = metrics.widthPixels
    screenHeight = metrics.heightPixels
    val x = fx.coerceIn(0f, 1f) * metrics.widthPixels
    val y = fy.coerceIn(0f, 1f) * metrics.heightPixels
    return PointF(x, y)
  }

  private fun send(path: Path, ms: Long): Boolean {
    val gesture = GestureDescription.Builder()
        .addStroke(GestureDescription.StrokeDescription(path, 0, ms.coerceIn(20L, 4000L)))
        .build()
    val result = dispatchGesture(gesture, null, null)
    if (loggedPoints < 20) {
      ++loggedPoints
      Log.i(TAG, "gesture ${ms}ms on ${screenWidth}x${screenHeight} -> $result")
    }
    return result
  }

  private fun doTap(fx: Float, fy: Float): Boolean {
    val p = point(fx, fy)
    val path = Path().apply { moveTo(p.x, p.y) }
    if (loggedPoints < 20) {
      ++loggedPoints
      Log.i(TAG, "tap %.4f,%.4f -> %.0f,%.0f on %dx%d".format(fx, fy, p.x, p.y, screenWidth, screenHeight))
    }
    return send(path, 60)
  }

  private fun doSwipe(x1: Float, y1: Float, x2: Float, y2: Float, ms: Long): Boolean {
    val a = point(x1, y1)
    val b = point(x2, y2)
    val path = Path().apply {
      moveTo(a.x, a.y)
      lineTo(b.x, b.y)
    }
    return send(path, ms)
  }

  // A wheel notch becomes a short drag, which is what a finger would do in a
  // list. amount > 0 scrolls down the page (content moves up).
  private fun doScroll(fx: Float, fy: Float, amount: Float): Boolean {
    val distance = (amount.coerceIn(-3f, 3f)) * 0.12f
    return doSwipe(fx, fy, fx, fy - distance, 180)
  }

  private fun doKey(name: String): Boolean {
    val action = when (name) {
      "back" -> GLOBAL_ACTION_BACK
      "home" -> GLOBAL_ACTION_HOME
      "recents" -> GLOBAL_ACTION_RECENTS
      "notifications" -> GLOBAL_ACTION_NOTIFICATIONS
      else -> return false
    }
    return performGlobalAction(action)
  }

  // Typing without an input method: the focused field gets its text with the
  // new characters inserted at the caret. The field's text is not the same as
  // its hint - a search bar that shows "Search" as its text would otherwise
  // swallow the first thing typed.
  private fun doText(value: String): Boolean {
    val root = rootInActiveWindow ?: return false
    val focused = root.findFocus(AccessibilityNodeInfo.FOCUS_INPUT)
    if (focused == null) {
      Log.i(TAG, "text: nothing focused")
      return false
    }
    if (!focused.isEditable) {
      Log.i(TAG, "text: focused node is not editable")
      return false
    }

    val hint = if (android.os.Build.VERSION.SDK_INT >= 26) {
      focused.hintText?.toString()
    } else {
      null
    }
    var existing = focused.text?.toString().orEmpty()
    if (!hint.isNullOrEmpty() && existing == hint) existing = ""

    val selectionStart = focused.textSelectionStart
    val selectionEnd = focused.textSelectionEnd
    val start = selectionStart.coerceIn(0, existing.length)
    val end = selectionEnd.coerceIn(start, existing.length)
    val updated = existing.substring(0, start) + value + existing.substring(end)

    val bundle = Bundle()
    bundle.putCharSequence(
        AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE, updated)
    val ok = focused.performAction(AccessibilityNodeInfo.ACTION_SET_TEXT, bundle)
    Log.i(TAG, "text: ${value.length} chars at $start..$end of ${existing.length} -> $ok")
    return ok
  }

  private fun focusedText(): String? {
    val root = rootInActiveWindow ?: return null
    val focused = root.findFocus(AccessibilityNodeInfo.FOCUS_INPUT) ?: return null
    val text = focused.text?.toString()
    return if (text.isNullOrEmpty()) null else text
  }
}

private typealias DisplayManagerHolder = android.hardware.display.DisplayManager
