package com.finnuen.finnphone.net

import android.content.Context
import android.content.Intent
import android.net.Uri
import com.finnuen.finnphone.BuildConfig
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.withContext
import java.net.HttpURLConnection
import java.net.URL

// A GET of releases/latest with redirects off: the tag is the last part of the
// redirect, and the endpoint has no rate limit. Nothing about the phone is sent,
// and a failure says nothing at all.
object Updates {
  private const val PAGE = "https://github.com/finnuen/finnPhone/releases/latest"
  private const val KEY_LAST_CHECK = "last_update_check"
  private const val DAY_SECONDS = 24L * 3600L

  val available = MutableStateFlow<String?>(null)

  suspend fun check(context: Context) = withContext(Dispatchers.IO) {
    val prefs = context.getSharedPreferences("finnphone", Context.MODE_PRIVATE)
    val now = System.currentTimeMillis() / 1000
    val last = prefs.getLong(KEY_LAST_CHECK, 0)
    if (last != 0L && now >= last && now - last < DAY_SECONDS) return@withContext
    prefs.edit().putLong(KEY_LAST_CHECK, now).apply()

    try {
      val connection = URL(PAGE).openConnection() as HttpURLConnection
      connection.instanceFollowRedirects = false
      connection.connectTimeout = 5000
      connection.readTimeout = 5000
      connection.requestMethod = "GET"
      connection.setRequestProperty("User-Agent", "finnPhone")
      connection.responseCode
      val location = connection.getHeaderField("Location")
      connection.disconnect()
      if (location == null) return@withContext
      val tag = location.substringAfterLast("/tag/", "").trim().trim('/')
      if (tag.isNotEmpty() && isNewer(tag, BuildConfig.VERSION_NAME)) {
        available.value = tag
      }
    } catch (_: Exception) {
      // A plane, a firewall and a GitHub outage look the same from here.
    }
  }

  // 1.10 is newer than 1.9; a missing part counts as zero.
  fun isNewer(candidate: String, current: String): Boolean {
    val a = candidate.trimStart('v', 'V').split('.').mapNotNull { it.toIntOrNull() }
    val b = current.trimStart('v', 'V').split('.').mapNotNull { it.toIntOrNull() }
    for (i in 0 until maxOf(a.size, b.size)) {
      val left = a.getOrElse(i) { 0 }
      val right = b.getOrElse(i) { 0 }
      if (left != right) return left > right
    }
    return false
  }

  fun open(context: Context) {
    val intent = Intent(Intent.ACTION_VIEW, Uri.parse(PAGE))
    intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
    context.startActivity(intent)
  }
}
