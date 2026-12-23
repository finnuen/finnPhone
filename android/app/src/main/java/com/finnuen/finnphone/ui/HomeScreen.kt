package com.finnuen.finnphone.ui

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Slider
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.finnuen.finnphone.BuildConfig
import com.finnuen.finnphone.net.Discovery
import com.finnuen.finnphone.net.Link
import com.finnuen.finnphone.net.TransferLog

@Composable
fun HomeScreen(
    phase: Link.Phase,
    message: String,
    session: Link.Session?,
    pcs: List<Discovery.Pc>,
    busy: Boolean,
    tetherRunning: Boolean,
    mirrorRunning: Boolean,
    cameraRunning: Boolean,
    cameraZoom: Float,
    cameraMaxZoom: Float,
    cameraCropName: String,
    transferStatus: String,
    transferLog: List<TransferLog.Entry>,
    controlEnabled: Boolean,
    updateAvailable: String?,
    onConnect: (Discovery.Pc) -> Unit,
    onDisconnect: () -> Unit,
    onStartMirror: () -> Unit,
    onStartCamera: () -> Unit,
    onFlipCamera: () -> Unit,
    onRotateCamera: () -> Unit,
    onCropCamera: () -> Unit,
    onZoomCamera: (Float) -> Unit,
    onClearTransfers: () -> Unit,
    onToggleTether: () -> Unit,
    onEnableControl: () -> Unit,
    onOpenUpdate: () -> Unit,
    onRefresh: () -> Unit,
) {
  Surface(Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.background) {
    Column(
        Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .statusBarsPadding()
            .navigationBarsPadding()
            .padding(24.dp)) {

      Text("finnPhone", style = MaterialTheme.typography.headlineLarge)
      Spacer(Modifier.height(4.dp))
      Text(
          "Version ${BuildConfig.VERSION_NAME}",
          style = MaterialTheme.typography.bodySmall,
          color = MaterialTheme.colorScheme.onSurfaceVariant)

      Spacer(Modifier.height(28.dp))

      if (session != null) {
        Card(Modifier.fillMaxWidth()) {
          Column(Modifier.padding(18.dp)) {
            Text(session.pcName, style = MaterialTheme.typography.titleLarge)
            Spacer(Modifier.height(6.dp))
            Text(
                if (session.host == "127.0.0.1") "Over the cable" else "Over Wi-Fi",
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.primary)
          }
        }
        Spacer(Modifier.height(20.dp))
        Button(
            onClick = onStartMirror,
            modifier = Modifier
                .fillMaxWidth()
                .height(56.dp)) {
          Text(
              if (mirrorRunning) "Stop mirroring" else "Start mirroring",
              style = MaterialTheme.typography.titleMedium)
        }
        if (mirrorRunning) {
          Spacer(Modifier.height(8.dp))
          Text(
              "The screen is on the computer.",
              style = MaterialTheme.typography.bodySmall,
              color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        Spacer(Modifier.height(10.dp))
        Button(
            onClick = onStartCamera,
            modifier = Modifier
                .fillMaxWidth()
                .height(56.dp)) {
          Text(
              if (cameraRunning) "Stop camera" else "Use the camera",
              style = MaterialTheme.typography.titleMedium)
        }
        if (cameraRunning) {
          Spacer(Modifier.height(8.dp))
          Text(
              "The camera is on the computer.",
              style = MaterialTheme.typography.bodySmall,
              color = MaterialTheme.colorScheme.onSurfaceVariant)
          Row {
            TextButton(onClick = onFlipCamera) { Text("Switch camera") }
            TextButton(onClick = onRotateCamera) { Text("Rotate") }
            TextButton(onClick = onCropCamera) { Text("Crop: $cameraCropName") }
          }
          Row(verticalAlignment = Alignment.CenterVertically) {
            Text("Zoom", style = MaterialTheme.typography.bodySmall)
            Slider(
                value = cameraZoom,
                onValueChange = onZoomCamera,
                valueRange = 1f..cameraMaxZoom.coerceAtLeast(1.01f),
                modifier = Modifier
                    .weight(1f)
                    .padding(horizontal = 10.dp))
            Text(
                String.format(java.util.Locale.US, "%.1fx", cameraZoom),
                style = MaterialTheme.typography.bodySmall)
          }
        }
        Spacer(Modifier.height(10.dp))
        Button(
            onClick = onToggleTether,
            modifier = Modifier
                .fillMaxWidth()
                .height(56.dp)) {
          Text(
              if (tetherRunning) "Stop using this internet" else "Use this computer's internet",
              style = MaterialTheme.typography.titleMedium)
        }
        if (tetherRunning) {
          Spacer(Modifier.height(8.dp))
          Text(
              "All traffic is going through the computer.",
              style = MaterialTheme.typography.bodySmall,
              color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        Spacer(Modifier.height(14.dp))
        Card(Modifier.fillMaxWidth()) {
          Row(
              Modifier.padding(16.dp),
              verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f)) {
              Text("Control", style = MaterialTheme.typography.titleSmall)
              Text(
                  if (controlEnabled) "Ready - the computer can tap and type"
                  else "Off - the computer can only watch",
                  style = MaterialTheme.typography.bodySmall,
                  color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            if (!controlEnabled) {
              TextButton(onClick = onEnableControl) { Text("Enable") }
            }
          }
        }
        Spacer(Modifier.height(10.dp))
        OutlinedButton(onClick = onDisconnect, modifier = Modifier.fillMaxWidth()) {
          Text("Disconnect")
        }
      } else {
        Text("Computers", style = MaterialTheme.typography.titleMedium)
        Spacer(Modifier.height(10.dp))

        if (pcs.isEmpty()) {
          Text(
              "No computer found. Start finnPhone on the PC and keep both on the " +
                  "same Wi-Fi, or plug in the cable.",
              style = MaterialTheme.typography.bodyMedium,
              color = MaterialTheme.colorScheme.onSurfaceVariant)
        } else {
          for (pc in pcs) {
            PcCard(pc = pc, enabled = !busy && phase != Link.Phase.Connecting, onClick = { onConnect(pc) })
            Spacer(Modifier.height(10.dp))
          }
        }

        Spacer(Modifier.height(6.dp))
        TextButton(onClick = onRefresh, enabled = !busy) { Text("Search again") }
      }

      if (busy) {
        Spacer(Modifier.height(16.dp))
        LinearProgressIndicator(Modifier.fillMaxWidth())
      }

      if (message.isNotEmpty()) {
        Spacer(Modifier.height(16.dp))
        Text(
            message,
            color = MaterialTheme.colorScheme.error,
            style = MaterialTheme.typography.bodyMedium)
      }

      if (transferStatus.isNotEmpty()) {
        Spacer(Modifier.height(16.dp))
        Text(transferStatus, style = MaterialTheme.typography.bodyMedium)
      }

      if (transferLog.isNotEmpty()) {
        Spacer(Modifier.height(20.dp))
        Card(Modifier.fillMaxWidth()) {
          Column(Modifier.padding(16.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
              Text("Files", style = MaterialTheme.typography.titleSmall)
              Spacer(Modifier.width(8.dp))
              Text(
                  "sort by last transfer",
                  style = MaterialTheme.typography.labelSmall,
                  color = MaterialTheme.colorScheme.onSurfaceVariant)
              Spacer(Modifier.weight(1f))
              TextButton(onClick = onClearTransfers) { Text("Clear") }
            }
            for (entry in transferLog) {
              Row(
                  Modifier
                      .fillMaxWidth()
                      .padding(vertical = 3.dp),
                  verticalAlignment = Alignment.CenterVertically) {
                Text(
                    (if (entry.sent) "\u25B2 " else "\u25BC ") + entry.name,
                    style = MaterialTheme.typography.bodySmall,
                    color = if (entry.ok) MaterialTheme.colorScheme.onSurface
                            else MaterialTheme.colorScheme.error,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f))
                Text(
                    android.text.format.Formatter.formatShortFileSize(
                        LocalContext.current, entry.bytes) + "  " + shortTime(entry.time),
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant)
              }
            }
          }
        }
      }

      if (updateAvailable != null) {
        Spacer(Modifier.height(20.dp))
        Card(Modifier.fillMaxWidth()) {
          Row(Modifier.padding(16.dp), verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f)) {
              Text("Version $updateAvailable is available", style = MaterialTheme.typography.titleSmall)
              Text(
                  "This is ${BuildConfig.VERSION_NAME}",
                  style = MaterialTheme.typography.bodySmall,
                  color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            TextButton(onClick = onOpenUpdate) { Text("Open") }
          }
        }
      }
    }
  }
}

@Composable
private fun PcCard(pc: Discovery.Pc, enabled: Boolean, onClick: () -> Unit) {  Card(Modifier.fillMaxWidth()) {
    Row(Modifier.padding(16.dp), verticalAlignment = Alignment.CenterVertically) {
      Column(Modifier.weight(1f)) {
        Text(
            if (pc.usb) "This computer" else pc.name,
            style = MaterialTheme.typography.titleMedium)
        Text(
            if (pc.usb) "Over the cable" else pc.host,
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant)
      }
      Button(onClick = onClick, enabled = enabled) { Text("Connect") }
    }
  }
}

@Composable
fun PinDialog(pcName: String, onCancel: () -> Unit, onSubmit: (String) -> Unit) {
  var pin by remember { mutableStateOf("") }

  AlertDialog(
      onDismissRequest = onCancel,
      title = { Text("Pair with $pcName") },
      text = {
        Column {
          Text("Type the six digit PIN shown on the computer.")
          Spacer(Modifier.height(12.dp))
          OutlinedTextField(
              value = pin,
              onValueChange = { typed ->
                if (typed.length <= 6 && typed.all { it.isDigit() }) pin = typed
              },
              singleLine = true,
              label = { Text("PIN") },
              keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.NumberPassword))
        }
      },
      confirmButton = {
        TextButton(onClick = { if (pin.length == 6) onSubmit(pin) }, enabled = pin.length == 6) {
          Text("Connect")
        }
      },
      dismissButton = {
        TextButton(onClick = onCancel) { Text("Cancel") }
      })
}

// A transfer's time, short: the clock for today, the date for older ones.
private fun shortTime(millis: Long): String {
  val pattern = if (System.currentTimeMillis() - millis < 24 * 3600 * 1000L) "HH:mm" else "dd/MM"
  return java.text.SimpleDateFormat(pattern, java.util.Locale.getDefault())
      .format(java.util.Date(millis))
}
