package com.finnuen.finnphone.net

import android.content.Context
import kotlinx.coroutines.flow.MutableStateFlow
import java.io.File

// Every file that moved between the phone and the computer, kept across
// launches in one text file and listed newest first. One line per transfer:
//
//   <millis>|s|e|<name-b64>|<bytes>|<ok>
//
// s/e is sent/received and ok is 0/1. The name is base64 because a file name
// may contain the separator. Lines written by 1.8 carried a count as a sixth
// field; they are read back as that many rows.
object TransferLog {
  data class Entry(
      val time: Long,
      val sent: Boolean,
      val name: String,
      val bytes: Long,
      val ok: Boolean,
  )

  val entries = MutableStateFlow<List<Entry>>(emptyList())
  private var file: File? = null

  fun init(context: Context) {
    file = File(context.filesDir, "transfers.txt")
    val loaded = read()
    entries.value = loaded
    // Written back once so a count left by 1.8 becomes plain rows on disk too.
    write(loaded)
  }

  // No limit: the list is the history, and a line is a few dozen bytes. The
  // same file moved twice is two rows, because the list is what happened.
  fun record(sent: Boolean, name: String, bytes: Long, ok: Boolean) {
    val list = listOf(Entry(System.currentTimeMillis(), sent, name, bytes, ok)) + entries.value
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
    if (parts.size < 5) return null
    val time = parts[0].toLongOrNull() ?: return null
    val bytes = parts[3].toLongOrNull() ?: return null
    return Entry(time, parts[1] == "s", b64Decode(parts[2]), bytes, parts[4] == "1")
  }

  // A stored line as rows. The sixth field was a count in 1.8; expanding it
  // gives back one row per transfer instead of losing the repeats.
  internal fun rows(line: String): List<Entry> {
    val entry = parse(line) ?: return emptyList()
    val count = line.split('|').getOrNull(5)?.toIntOrNull() ?: 1
    return List(count.coerceIn(1, 1000)) { entry }
  }

  private fun read(): List<Entry> {
    val f = file ?: return emptyList()
    if (!f.exists()) return emptyList()
    return try {
      f.readLines().flatMap { rows(it) }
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
