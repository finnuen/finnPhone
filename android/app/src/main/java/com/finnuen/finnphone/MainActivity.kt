package com.finnuen.finnphone

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.media.projection.MediaProjectionManager
import android.net.Uri
import android.net.VpnService
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.core.content.ContextCompat
import androidx.lifecycle.lifecycleScope
import com.finnuen.finnphone.capture.CameraControl
import com.finnuen.finnphone.data.Settings
import com.finnuen.finnphone.net.Discovery
import com.finnuen.finnphone.net.FileTransfer
import com.finnuen.finnphone.net.Link
import com.finnuen.finnphone.net.Proto
import com.finnuen.finnphone.net.TransferLog
import com.finnuen.finnphone.net.Updates
import com.finnuen.finnphone.service.CameraService
import com.finnuen.finnphone.service.ControlService
import com.finnuen.finnphone.service.LinkService
import com.finnuen.finnphone.service.MirrorService
import com.finnuen.finnphone.service.TetherService
import com.finnuen.finnphone.ui.FinnPhoneTheme
import com.finnuen.finnphone.ui.HomeScreen
import com.finnuen.finnphone.ui.PinDialog
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

class MainActivity : ComponentActivity() {
  private lateinit var projectionManager: MediaProjectionManager
  private var busy by mutableStateOf(false)
  private var pinTarget by mutableStateOf<Discovery.Pc?>(null)

  private val captureLauncher =
      registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
        val data = result.data
        val session = Link.session.value
        if (result.resultCode == Activity.RESULT_OK && data != null && session != null) {
          MirrorService.start(this, result.resultCode, data, session)
        }
      }

  // Android asks once, outside the app, for permission to route its traffic.
  private val vpnLauncher =
      registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
        val session = Link.session.value
        if (result.resultCode == Activity.RESULT_OK && session != null) {
          TetherService.start(this, session)
        } else {
          Link.message.value = "The tunnel needs Android's permission to route traffic."
        }
      }

  private val notificationPermission =
      registerForActivityResult(ActivityResultContracts.RequestPermission()) { }

  private val cameraPermission =
      registerForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
        if (granted) {
          startCamera()
        } else {
          Link.message.value = "The camera needs Android's permission."
        }
      }

  override fun onCreate(savedInstanceState: Bundle?) {
    super.onCreate(savedInstanceState)
    projectionManager = getSystemService(MediaProjectionManager::class.java)

    if (Build.VERSION.SDK_INT >= 33 &&
        ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS) !=
        PackageManager.PERMISSION_GRANTED) {
      notificationPermission.launch(Manifest.permission.POST_NOTIFICATIONS)
    }

    Discovery.start()

    handleShare(intent)

    setContent {
      FinnPhoneTheme {
        val phase by Link.phase.collectAsState()
        val message by Link.message.collectAsState()
        val session by Link.session.collectAsState()
        val pcs by Discovery.pcs.collectAsState()
        var tetherRunning by remember { mutableStateOf(Settings.tetherRunning) }
        var mirrorRunning by remember { mutableStateOf(Settings.mirrorRunning) }
        var cameraRunning by remember { mutableStateOf(Settings.cameraRunning) }
        val cameraState by CameraControl.state.collectAsState()
        val cameraMaxZoom by CameraControl.maxZoom.collectAsState()
        // Polled rather than observed: the switches live outside this screen
        // (a service, or Android's own accessibility page) and can change while
        // it is open.
        var controlEnabled by remember { mutableStateOf(ControlService.isEnabledIn(this@MainActivity)) }
        val updateAvailable by Updates.available.collectAsState()
        val transferStatus by FileTransfer.status.collectAsState()
        val transferLog by TransferLog.entries.collectAsState()
        LaunchedEffect(Unit) { Updates.check(this@MainActivity) }
        LaunchedEffect(Unit) {
          while (true) {
            tetherRunning = Settings.tetherRunning
            mirrorRunning = Settings.mirrorRunning
            cameraRunning = Settings.cameraRunning
            controlEnabled = ControlService.isEnabledIn(this@MainActivity)
            delay(1000)
          }
        }

        HomeScreen(
            phase = phase,
            message = message,
            session = session,
            pcs = pcs,
            busy = busy,
            tetherRunning = tetherRunning,
            mirrorRunning = mirrorRunning,
            cameraRunning = cameraRunning,
            cameraZoom = cameraState.zoom,
            cameraMaxZoom = cameraMaxZoom,
            cameraCropName = CameraControl.cropNames[cameraState.crop],
            transferStatus = transferStatus,
            transferLog = transferLog,
            controlEnabled = controlEnabled,
            updateAvailable = updateAvailable,
            onConnect = { pc -> connect(pc, null) },
            onDisconnect = { disconnectEverything() },
            onStartMirror = { if (mirrorRunning) stopMirror() else startCapture() },
            onStartCamera = { if (cameraRunning) stopCamera() else startCameraFlow() },
            onFlipCamera = { CameraControl.flipLens() },
            onRotateCamera = { CameraControl.rotate() },
            onCropCamera = { CameraControl.cycleCrop() },
            onZoomCamera = { CameraControl.setZoom(it) },
            onClearTransfers = { TransferLog.clear() },
            onToggleTether = { if (tetherRunning) stopTether() else startTether() },
            onEnableControl = { openAccessibilitySettings() },
            onOpenUpdate = { Updates.open(this@MainActivity) },
            onRefresh = { Discovery.refresh() })

        val target = pinTarget
        if (target != null) {
          PinDialog(
              pcName = if (target.usb) "this computer" else target.name,
              onCancel = { pinTarget = null },
              onSubmit = { pin ->
                pinTarget = null
                connect(target, pin)
              })
        }
      }
    }
  }

  override fun onDestroy() {
    Discovery.stop()
    super.onDestroy()
  }

  override fun onNewIntent(intent: Intent) {
    super.onNewIntent(intent)
    setIntent(intent)
    handleShare(intent)
  }

  // Another app shared a file into finnPhone: it goes over the control link.
  // The content URI is readable here because the grant comes with the intent.
  private fun handleShare(intent: Intent?) {
    if (intent == null) return
    val action = intent.action
    if (action != Intent.ACTION_SEND && action != Intent.ACTION_SEND_MULTIPLE) return

    val uris = ArrayList<Uri>()
    if (action == Intent.ACTION_SEND) {
      val uri = if (Build.VERSION.SDK_INT >= 33) {
        intent.getParcelableExtra(Intent.EXTRA_STREAM, Uri::class.java)
      } else {
        @Suppress("DEPRECATION")
        intent.getParcelableExtra(Intent.EXTRA_STREAM)
      }
      if (uri != null) uris.add(uri)
    } else {
      val list = if (Build.VERSION.SDK_INT >= 33) {
        intent.getParcelableArrayListExtra(Intent.EXTRA_STREAM, Uri::class.java)
      } else {
        @Suppress("DEPRECATION")
        intent.getParcelableArrayListExtra(Intent.EXTRA_STREAM)
      }
      if (list != null) uris.addAll(list)
    }
    if (uris.isEmpty()) return

    if (Link.session.value == null) {
      Link.message.value = "Connect to the computer first, then share again."
      return
    }
    lifecycleScope.launch(Dispatchers.IO) {
      uris.forEachIndexed { i, uri ->
        FileTransfer.upload(this@MainActivity, uri, i + 1, uris.size)
      }
    }
  }

  private fun connect(pc: Discovery.Pc, pin: String?) {
    // A cable always wins, whatever row was tapped: the reverse tunnel is
    // faster and does not depend on the router.
    val target = if (!pc.usb && Discovery.usbAvailable.value) {
      pc.copy(host = "127.0.0.1", port = Proto.CONTROL_PORT, usb = true)
    } else {
      pc
    }

    lifecycleScope.launch {
      busy = true
      when (val outcome = Link.connect(target.host, target.port, pin, Settings.deviceName)) {
        // The connection outlives the screen: a foreground service keeps it
        // (and its notification) alive when the app goes to the background.
        is Link.Outcome.Ok -> LinkService.start(this@MainActivity)
        is Link.Outcome.NeedPin -> pinTarget = target
        is Link.Outcome.Failed -> Link.message.value = outcome.reason
      }
      busy = false
    }
  }

  private fun startCapture() {
    // One video stream: the camera goes off before the screen goes on.
    if (Settings.cameraRunning) stopCamera()
    captureLauncher.launch(projectionManager.createScreenCaptureIntent())
  }

  private fun startCameraFlow() {
    if (Settings.mirrorRunning) stopMirror()
    if (ContextCompat.checkSelfPermission(this, Manifest.permission.CAMERA) ==
        PackageManager.PERMISSION_GRANTED) {
      startCamera()
    } else {
      cameraPermission.launch(Manifest.permission.CAMERA)
    }
  }

  private fun startCamera() {
    val session = Link.session.value ?: return
    CameraService.start(this, session)
  }

  private fun stopCamera() {
    CameraService.stop(this)
  }

  private fun startTether() {
    val intent = VpnService.prepare(this)
    if (intent != null) {
      vpnLauncher.launch(intent)
    } else {
      val session = Link.session.value ?: return
      TetherService.start(this, session)
    }
  }

  private fun stopTether() {
    TetherService.stop(this)
  }

  private fun stopMirror() {
    startService(Intent(this, MirrorService::class.java).setAction(MirrorService.ACTION_STOP))
  }

  // Disconnecting means the session and everything that depends on it: leaving
  // a VPN behind with no control link would strand the phone's traffic.
  private fun disconnectEverything() {
    stopMirror()
    stopCamera()
    stopTether()
    LinkService.stop(this)
    Link.disconnect()
  }

  private fun openAccessibilitySettings() {
    // Android owns this switch; the most an app may do is open the page.
    val intent = Intent(android.provider.Settings.ACTION_ACCESSIBILITY_SETTINGS)
    startActivity(intent)
  }
}
