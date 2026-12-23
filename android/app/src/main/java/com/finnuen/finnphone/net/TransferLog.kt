package com.finnuen.finnphone.net

import android.content.Context
import kotlinx.coroutines.flow.MutableStateFlow
import java.io.File

// What has moved between the phone and the computer, kept across launches in
// one text file so the app can show it. One line per file:
//
//   <millis>|s|e|<name-b64>|<bytes>|<ok>
//
// s/e is sent/received, ok is 0/1, and the name is base64 because a file name
// may contain the separator.
object TransferLog {
  data class Entry(
      val time: Long,
      val sent: Boolean,
      val name: String,
      val bytes: Long,
      val ok: Boolean,
  )

  private const val LIMIT = 100
  val entries = MutableStateFlow<List<Entry>>(emptyList())
  private var file: File? = null

  fun init(context: Context) {
    file = File(context.filesDir, "transfers.txt")
    entries.value = read()
  }

  fun record(sent: Boolean, name: String, bytes: Long, ok: Boolean) {
    val list = (listOf(Entry(System.currentTimeMillis(), sent, name, bytes, ok)) + entries.value)
        .take(LIMIT)
    entries.value = list
    write(list)
  }

  fun clear() {
    entries.value = emptyList()
    file?.delete()
  }

  fun format(entry: Entry): String =
      "${entry.time}|${if (entry.sent) "s" else "e"}|${b64Encode(entry.name)}|${entry.bytes}|" +
          (if (entry.ok) "1" else "0")

  fun parse(line: String): Entry? {
    val parts = line.split('|')
    if (parts.size != 5) return null
    val time = parts[0].toLongOrNull() ?: return null
    val bytes = parts[3].toLongOrNull() ?: return null
    return Entry(time, parts[1] == "s", b64Decode(parts[2]), bytes, parts[4] == "1")
  }

  private fun read(): List<Entry> {
    val f = file ?: return emptyList()
    if (!f.exists()) return emptyList()
    return try {
      f.readLines().mapNotNull { parse(it) }
    } catch (_: Exception) {
      emptyList()
    }
  }

  private fun write(list: List<Entry>) {
    val f = file ?: return
    try {
      f.writeText(list.joinToString("\n") { format(it) })
    } catch (_: Exception) {
    }
  }
}
