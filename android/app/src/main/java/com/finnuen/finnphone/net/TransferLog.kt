package com.finnuen.finnphone.net

import android.content.Context
import kotlinx.coroutines.flow.MutableStateFlow
import java.io.File

// What has moved between the phone and the computer, kept across launches in
// one text file so the app can show it. One line per file, not per transfer:
// sending the same file again updates its line - newer time, higher count -
// instead of adding another identical row. Lines look like
//
//   <millis>|s|e|<name-b64>|<bytes>|<ok>|<count>
//
// s/e is sent/received and ok is 0/1. The name is base64 because a file name
// may contain the separator; a line from before the count existed (five
// fields) reads as count 1.
object TransferLog {
  data class Entry(
      val time: Long,
      val sent: Boolean,
      val name: String,
      val bytes: Long,
      val ok: Boolean,
      val count: Int = 1,
  )

  val entries = MutableStateFlow<List<Entry>>(emptyList())
  private var file: File? = null

  fun init(context: Context) {
    file = File(context.filesDir, "transfers.txt")
    val loaded = merge(read())
    entries.value = loaded
    // Older builds wrote one line per transfer; the folded result is written
    // back once so the file and the screen agree from then on.
    write(loaded)
  }

  // There is no limit: the list is the history, and a line is a few dozen
  // bytes. The newest entry is first.
  fun record(sent: Boolean, name: String, bytes: Long, ok: Boolean) {
    val previous = entries.value.firstOrNull { it.name == name && it.sent == sent }
    val entry = Entry(
        System.currentTimeMillis(), sent, name, bytes, ok, (previous?.count ?: 0) + 1)
    val list = listOf(entry) + entries.value.filterNot { it.name == name && it.sent == sent }
    entries.value = list
    write(list)
  }

  fun clear() {
    entries.value = emptyList()
    file?.delete()
  }

  fun format(entry: Entry): String =
      "${entry.time}|${if (entry.sent) "s" else "e"}|${b64Encode(entry.name)}|${entry.bytes}|" +
          "${if (entry.ok) 1 else 0}|${entry.count}"

  fun parse(line: String): Entry? {
    val parts = line.split('|')
    if (parts.size < 5) return null
    val time = parts[0].toLongOrNull() ?: return null
    val bytes = parts[3].toLongOrNull() ?: return null
    val count = parts.getOrNull(5)?.toIntOrNull() ?: 1
    return Entry(time, parts[1] == "s", b64Decode(parts[2]), bytes, parts[4] == "1", count)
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

  // One row per file and direction: an older file may hold several lines for
  // the same file, and the newest of them keeps the time and size while the
  // counts add up.
  internal fun merge(list: List<Entry>): List<Entry> {
    val out = ArrayList<Entry>(list.size)
    for (entry in list) {
      val at = out.indexOfFirst { it.name == entry.name && it.sent == entry.sent }
      if (at < 0) {
        out.add(entry)
      } else {
        val old = out[at]
        val newer = entry.time >= old.time
        out[at] = old.copy(
            time = maxOf(old.time, entry.time),
            bytes = if (newer) entry.bytes else old.bytes,
            ok = if (newer) entry.ok else old.ok,
            count = old.count + entry.count)
      }
    }
    return out
  }

  private fun write(list: List<Entry>) {
    val f = file ?: return
    try {
      f.writeText(list.joinToString("\n") { format(it) })
    } catch (_: Exception) {
    }
  }
}
