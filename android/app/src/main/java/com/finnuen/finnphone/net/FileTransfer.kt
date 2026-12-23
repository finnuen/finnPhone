package com.finnuen.finnphone.net

import android.content.ContentValues
import android.content.Context
import android.net.Uri
import android.provider.MediaStore
import android.provider.OpenableColumns
import kotlinx.coroutines.flow.MutableStateFlow
import java.io.File
import java.io.InputStream

// Files between the computer and the phone: what arrives is written into
// Download/finnPhone through MediaStore (which needs no storage permission),
// and what another app shares into finnPhone is uploaded over the control link.
object FileTransfer {
  // "Receiving photo.jpg 45%", empty when nothing is moving. The screen shows it.
  val status = MutableStateFlow("")

  private var appContext: Context? = null

  fun init(context: Context) {
    appContext = context.applicationContext
    TransferNotice.init(context)
    TransferLog.init(context)
  }

  // The computer sends a relative path; it is kept, minus anything that could
  // climb out of the Download folder or that a file system would refuse.
  fun safePath(name: String): String? {
    val parts = name.split('/', '\\')
        .map { it.trim() }
        .filter { it.isNotEmpty() && it != "." && it != ".." }
        .map { segment ->
          segment.map { c ->
            if (c.isLetterOrDigit() || c in " ._-()[]{}!@#+=,;") c else '_'
          }.joinToString("").take(200)
        }
        .filter { it.isNotEmpty() }
    if (parts.isEmpty()) return null
    return parts.joinToString("/")
  }

  // Writes one incoming file. Runs on the control link's reader thread, and
  // consumes the bytes even when nothing can be saved, or the stream would
  // lose its place and every later line would be nonsense.
  fun receive(reader: LineReader, name: String, size: Long): Boolean {
    val context = appContext
    val safe = safePath(name)
    var saved = false
    try {
      val uri = if (context != null && safe != null) {
        val leaf = safe.substringAfterLast('/')
        val parent = safe.substringBeforeLast('/', "")
        val relative = "Download/finnPhone/" + if (parent.isEmpty()) "" else "$parent/"
        val values = ContentValues().apply {
          put(MediaStore.MediaColumns.DISPLAY_NAME, leaf)
          put(MediaStore.MediaColumns.RELATIVE_PATH, relative)
          put(MediaStore.MediaColumns.IS_PENDING, 1)
        }
        context.contentResolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values)
      } else {
        null
      }

      if (uri != null) {
        var got = 0L
        val leaf = safe!!.substringAfterLast('/')
        val ok = context!!.contentResolver.openOutputStream(uri)?.use { out ->
          val buffer = ByteArray(64 * 1024)
          while (got < size) {
            val want = minOf(buffer.size.toLong(), size - got).toInt()
            if (!reader.readExact(buffer, 0, want)) return@use false
            out.write(buffer, 0, want)
            got += want
            val percent = (got * 100 / maxOf(size, 1L)).toInt()
            status.value = "Receiving $leaf $percent%"
            TransferNotice.progress("Receiving", "$leaf  $percent%", percent)
          }
          true
        } ?: false
        if (ok) {
          val done = ContentValues().apply { put(MediaStore.MediaColumns.IS_PENDING, 0) }
          context.contentResolver.update(uri, done, null, null)
          saved = true
        } else {
          context.contentResolver.delete(uri, null, null)
        }
      } else {
        val buffer = ByteArray(64 * 1024)
        var got = 0L
        while (got < size) {
          val want = minOf(buffer.size.toLong(), size - got).toInt()
          if (!reader.readExact(buffer, 0, want)) return false
          got += want
        }
      }
    } finally {
      status.value = ""
      TransferNotice.clear()
    }

    TransferLog.record(sent = false, name = safe ?: name, bytes = size, ok = saved)
    if (saved) {
      Link.send("FILESAVED " + b64Encode(safe!!))
    } else {
      Link.send("FILEFAIL " + b64Encode(name))
    }
    return saved
  }

  // Sends a file another app shared into finnPhone. False when there is no
  // session or the stream failed. [index]/[total] are only for the wording.
  fun upload(context: Context, uri: Uri, index: Int = 1, total: Int = 1): Boolean {
    var name = "shared"
    var size = -1L
    try {
      context.contentResolver.query(
          uri,
          arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE),
          null, null, null)?.use { cursor ->
        if (cursor.moveToFirst()) {
          name = cursor.getString(0) ?: name
          size = cursor.getLong(1)
        }
      }
    } catch (_: Exception) {
    }

    // A FILE line carries the size up front, so a source whose length is
    // unknown is copied once into the cache first.
    val cached = File(context.cacheDir, "share.tmp")
    var input: InputStream? = null
    try {
      input = context.contentResolver.openInputStream(uri) ?: return false
      if (size < 0) {
        cached.outputStream().use { out -> input!!.copyTo(out) }
        input.close()
        size = cached.length()
        input = cached.inputStream()
      }
      val sent = Link.sendFile(name, size, input!!) { done, total_bytes ->
        val percent = (done * 100 / maxOf(total_bytes, 1L)).toInt()
        status.value = "Sending $name ($index/$total) $percent%"
        TransferNotice.progress(
            "Sending", "$name  ($index/$total)  $percent%", percent)
      }
      status.value = if (sent) "Sent $name" else ""
      TransferLog.record(sent = true, name = name, bytes = size, ok = sent)
      TransferNotice.clear()
      return sent
    } catch (e: Exception) {
      status.value = "Sending $name failed: ${e.message}"
      TransferLog.record(sent = true, name = name, bytes = size, ok = false)
      TransferNotice.clear()
      return false
    } finally {
      try {
        input?.close()
      } catch (_: Exception) {
      }
      cached.delete()
    }
  }
}
