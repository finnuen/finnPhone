package com.finnuen.finnphone.service

import android.app.NotificationChannel
import android.app.NotificationManager as AndroidNotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.net.VpnService
import android.os.Build
import android.os.ParcelFileDescriptor
import android.util.Log
import androidx.core.app.NotificationCompat
import com.finnuen.finnphone.MainActivity
import com.finnuen.finnphone.R
import com.finnuen.finnphone.data.Settings
import com.finnuen.finnphone.net.Link
import com.finnuen.finnphone.net.Proto
import hev.htproxy.TProxyService
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import java.io.File

// The phone's side of the tether: a tun device whose packets go to the
// computer's SOCKS5 server, which resolves and dials them out through its own
// connection. hev-socks5-tunnel is the userspace TCP/IP half.
class TetherService : VpnService() {
  companion object {
    private const val TAG = "finnPhone"
    private const val CHANNEL_ID = "tether"
    private const val NOTIFICATION_ID = 2

    const val ACTION_START = "com.finnuen.finnphone.action.TETHER_START"
    const val ACTION_STOP = "com.finnuen.finnphone.action.TETHER_STOP"

    private const val EXTRA_HOST = "host"
    private const val EXTRA_PORT = "port"
    private const val EXTRA_SID = "sid"
    private const val EXTRA_PC = "pc"

    fun start(context: Context, session: Link.Session) {
      val intent = Intent(context, TetherService::class.java).apply {
        action = ACTION_START
        putExtra(EXTRA_HOST, session.host)
        putExtra(EXTRA_PORT, session.tetherPort)
        putExtra(EXTRA_SID, session.sid)
        putExtra(EXTRA_PC, session.pcName)
      }
      // A VpnService is bound by the system while the tunnel is up, so it does
      // not need to be a foreground service. Starting it with
      // startForegroundService would demand startForeground within five
      // seconds, and there is no foreground service type for a VPN.
      context.startService(intent)
    }

    fun stop(context: Context) {
      context.startService(
          Intent(context, TetherService::class.java).setAction(ACTION_STOP))
    }
  }

  private var tun: ParcelFileDescriptor? = null
  private var tunnelThread: Thread? = null
  private var linkJob: Job? = null
  private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)

  override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
    if (intent == null) {
      stopSelf()
      return START_NOT_STICKY
    }
    if (intent.action == ACTION_STOP) {
      // A VpnService bound by the system is not destroyed by stopSelf alone;
      // closing the tun is what removes the VPN, and the binding follows.
      stopTunnel()
      stopSelf()
      return START_NOT_STICKY
    }

    val host = intent.getStringExtra(EXTRA_HOST).orEmpty()
    val port = intent.getIntExtra(EXTRA_PORT, Proto.TETHER_PORT)
    val sid = intent.getStringExtra(EXTRA_SID).orEmpty()
    val pcName = intent.getStringExtra(EXTRA_PC).orEmpty()

    if (host.isEmpty() || sid.isEmpty()) {
      stopSelf()
      return START_NOT_STICKY
    }

    stopTunnel()

    val config = writeConfig(host, port, sid)
    if (config == null) {
      Link.message.value = "Could not write the tunnel configuration."
      stopSelf()
      return START_NOT_STICKY
    }

    val builder = Builder()
        .setSession("finnPhone")
        .setMtu(1400)
        .addAddress("198.18.0.1", 32)
        .addAddress("fc00::1", 128)
        .addRoute("0.0.0.0", 0)
        .addRoute("::", 0)
        .addDnsServer("1.1.1.1")
        .addDnsServer("8.8.8.8")

    // Our own sockets must not go back into the tunnel, or the proxy
    // connection would loop.
    try {
      builder.addDisallowedApplication(packageName)
    } catch (e: Exception) {
      Log.w(TAG, "could not exclude ourselves from the tunnel: ${e.message}")
    }

    val fd = try {
      builder.establish()
    } catch (e: Exception) {
      Log.w(TAG, "vpn establish failed: ${e.message}")
      null
    }
    if (fd == null) {
      Link.message.value = "Android refused to start the tunnel."
      stopSelf()
      return START_NOT_STICKY
    }
    tun = fd
    // Keep ownership of the descriptor: hev reads from it, and closing it is
    // what actually takes the VPN down. detachFd would hand it over and leave
    // Android with a tunnel nobody can close.
    val rawFd = fd.fd

    // TProxyStartService blocks until the tunnel stops, so it owns a thread.
    // TProxyStartService starts the tunnel on its own thread and returns at
    // once, so its return value says "started", not "finished". Clearing the
    // flag here is what made the button lie.
    tunnelThread = Thread({
      Log.i(TAG, "tunnel starting: socks5 at $host:$port")
      val started = TProxyService.TProxyStartService(config.absolutePath, rawFd)
      Log.i(TAG, "tunnel start returned $started")
      if (!started) {
        Settings.tetherRunning = false
        showNotification(null, null)
        stopSelf()
      }
    }, "finnPhoneTether").apply { start() }
    Settings.tetherRunning = true
    showNotification(pcName, host)
    watchLink()
    Log.i(TAG, "tether running")

    return START_NOT_STICKY
  }

  override fun onRevoke() {
    Log.i(TAG, "stop: revoked")
    stopTunnel()
    stopSelf()
  }

  override fun onDestroy() {
    stopTunnel()
    linkJob?.cancel()
    scope.cancel()
    showNotification(null, null)
    super.onDestroy()
  }

  private fun watchLink() {
    linkJob?.cancel()
    linkJob = scope.launch {
      Link.phase.collect { phase ->
        if (phase == Link.Phase.Error || phase == Link.Phase.Idle) {
          Log.i(TAG, "stop: link $phase")
          stopTunnel()
          stopSelf()
        }
      }
    }
  }

  private fun stopTunnel() {
    Log.i(TAG, "stopTunnel")
    Settings.tetherRunning = false
    try {
      val stopped = TProxyService.TProxyStopService()
      Log.i(TAG, "TProxyStopService -> $stopped")
    } catch (e: Exception) {
      Log.w(TAG, "stop: ${e.message}")
    }
    // Give the tunnel thread a moment to unwind, then close the tun. Closing it
    // is what removes the VPN from Android's point of view.
    try {
      Thread.sleep(150)
    } catch (_: InterruptedException) {
    }
    try {
      tun?.close()
    } catch (e: Exception) {
      Log.w(TAG, "closing tun: ${e.message}")
    }
    tun = null
    try {
      tunnelThread?.join(1500)
    } catch (_: InterruptedException) {
    }
    tunnelThread = null
  }

  private fun writeConfig(host: String, port: Int, sid: String): File? {
    return try {
      val file = File(filesDir, "hev.conf")
      file.writeText(
          """
          tunnel:
            name: tun0
            mtu: 1400
            ipv4: 198.18.0.1
            ipv6: 'fc00::1'
          socks5:
            address: $host
            port: $port
            udp: 'tcp'
            username: '$sid'
            password: 'finnphone'
          misc:
            log-level: info
          """.trimIndent() + "\n")
      file
    } catch (e: Exception) {
      Log.w(TAG, "config: ${e.message}")
      null
    }
  }

  private fun showNotification(pcName: String?, host: String?) {
    val manager = getSystemService(AndroidNotificationManager::class.java) ?: return
    if (Build.VERSION.SDK_INT >= 26) {
      manager.createNotificationChannel(
          NotificationChannel(
              CHANNEL_ID,
              "Internet through the computer",
              AndroidNotificationManager.IMPORTANCE_LOW))
    }

    if (pcName == null) {
      manager.cancel(NOTIFICATION_ID)
      return
    }

    val stop = PendingIntent.getService(
        this,
        2,
        Intent(this, TetherService::class.java).setAction(ACTION_STOP),
        PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
    val open = PendingIntent.getActivity(
        this,
        3,
        Intent(this, MainActivity::class.java),
        PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)

    val text = if (pcName.isEmpty()) {
      "Internet through the computer"
    } else {
      "Internet through $pcName"
    }

    try {
      manager.notify(
          NOTIFICATION_ID,
          NotificationCompat.Builder(this, CHANNEL_ID)
              .setContentTitle("finnPhone")
              .setContentText(text)
              .setSmallIcon(R.drawable.ic_notification)
              .setOngoing(true)
              .setContentIntent(open)
              .addAction(0, "Stop", stop)
              .build())
    } catch (e: Exception) {
      Log.w(TAG, "notification: ${e.message}")
    }
  }
}
