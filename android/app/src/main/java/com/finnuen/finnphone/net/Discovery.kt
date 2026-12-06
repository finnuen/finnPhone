package com.finnuen.finnphone.net

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetSocketAddress
import java.net.Socket

// Finds computers on the local network, plus the one on the end of a USB cable.
// A cable always wins: it is faster and it does not depend on the router.
object Discovery {
  data class Pc(
      val name: String,
      val host: String,
      val port: Int,
      val usb: Boolean,
  )

  val pcs = MutableStateFlow<List<Pc>>(emptyList())
  val usbAvailable = MutableStateFlow(false)

  private var scope: CoroutineScope? = null
  private var socket: DatagramSocket? = null
  private val seen = LinkedHashMap<String, Pair<Pc, Long>>()
  private const val STALE_MS = 7000L

  fun start() {
    if (scope != null) return
    val s = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    scope = s
    s.launch { receiveLoop() }
    s.launch { usbLoop() }
    s.launch { publishLoop() }
  }

  fun stop() {
    scope?.cancel()
    scope = null
    try {
      socket?.close()
    } catch (_: Exception) {
    }
    socket = null
    synchronized(seen) { seen.clear() }
    pcs.value = emptyList()
    usbAvailable.value = false
  }

  fun refresh() {
    // The list republishes on its own every second; this is only here so the
    // button has something to do when the network has gone quiet.
    publish()
  }

  private suspend fun receiveLoop() {
    try {
      val s = DatagramSocket(null)
      s.reuseAddress = true
      s.broadcast = true
      s.bind(InetSocketAddress(Proto.DISCOVERY_PORT))
      socket = s
      val buffer = ByteArray(2048)
      while (true) {
        val packet = DatagramPacket(buffer, buffer.size)
        s.receive(packet)
        val line = String(packet.data, 0, packet.length, Charsets.UTF_8)
        val announcement = parseAnnouncement(line) ?: continue
        val host = packet.address?.hostAddress ?: continue
        synchronized(seen) {
          seen[host] = Pc(announcement.name, host, announcement.port, false) to
              System.currentTimeMillis()
        }
        publish()
      }
    } catch (e: Exception) {
      // Socket closed on stop, or the port is taken by something else.
      publish()
    }
  }

  private suspend fun usbLoop() {
    while (true) {
      var ok = false
      try {
        Socket().use { probe ->
          probe.connect(InetSocketAddress("127.0.0.1", Proto.CONTROL_PORT), 400)
          ok = true
        }
      } catch (_: Exception) {
        ok = false
      }
      if (usbAvailable.value != ok) {
        usbAvailable.value = ok
        publish()
      }
      delay(2000)
    }
  }

  private suspend fun publishLoop() {
    while (true) {
      publish()
      delay(1000)
    }
  }

  private fun publish() {
    val now = System.currentTimeMillis()
    val list = ArrayList<Pc>()
    synchronized(seen) {
      val dead = seen.filterValues { now - it.second > STALE_MS }.keys
      for (key in dead) seen.remove(key)
      list.addAll(seen.values.map { it.first })
    }
    list.sortBy { it.name.lowercase() }
    if (usbAvailable.value) {
      list.add(0, Pc(name = "USB", host = "127.0.0.1", port = Proto.CONTROL_PORT, usb = true))
    }
    if (list != pcs.value) pcs.value = list
  }
}
