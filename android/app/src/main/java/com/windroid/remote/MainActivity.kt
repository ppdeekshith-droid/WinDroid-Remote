package com.windroid.remote

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import org.webrtc.EglBase

class MainActivity : ComponentActivity() {
    private lateinit var egl: EglBase
    private lateinit var renderer: RemoteVideoRenderer
    private lateinit var repository: ConnectionRepository
    private var status by mutableStateOf("Disconnected")
    private var statistics by mutableStateOf(StreamStatistics())
    private val hosts = mutableStateListOf<String>()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        egl = EglBase.create()
        renderer = RemoteVideoRenderer(this, egl.eglBaseContext) { width, height, fps ->
            runOnUiThread {
                statistics = statistics.copy(width = width, height = height, decodedFps = fps)
            }
        }
        repository = ConnectionRepository(
            this,
            egl.eglBaseContext,
            onState = { value -> runOnUiThread { status = value } },
            onHosts = { found -> runOnUiThread { hosts.clear(); hosts.addAll(found) } },
            onStatistics = { value -> runOnUiThread { statistics = value } },
        )
        setContent {
            MaterialTheme {
                ConnectionScreen(
                    hosts = hosts,
                    status = status,
                    statistics = statistics,
                    renderer = renderer,
                    onDiscover = repository::discover,
                    onConnect = { url, deviceId, secret, hostId ->
                        repository.connect(url, deviceId, secret, hostId, renderer)
                    },
                    onDisconnect = repository::disconnect,
                )
            }
        }
    }

    override fun onDestroy() {
        repository.close()
        renderer.release()
        egl.release()
        super.onDestroy()
    }
}

@androidx.compose.runtime.Composable
private fun ConnectionScreen(
    hosts: List<String>,
    status: String,
    statistics: StreamStatistics,
    renderer: RemoteVideoRenderer,
    onDiscover: (String, String, String) -> Unit,
    onConnect: (String, String, String, String) -> Unit,
    onDisconnect: () -> Unit,
) {
    var signalingUrl by androidx.compose.runtime.remember { mutableStateOf("https://192.168.31.99:8765") }
    var deviceId by androidx.compose.runtime.remember { mutableStateOf("android-viewer") }
    var sharedSecret by androidx.compose.runtime.remember { mutableStateOf("") }
    var hostId by androidx.compose.runtime.remember { mutableStateOf("windows-host") }
    Column(
        modifier = Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        Text("WinDroid Remote", style = MaterialTheme.typography.headlineMedium)
        Text("Windows desktop streaming over an authenticated local network")
        OutlinedTextField(
            value = signalingUrl,
            onValueChange = { signalingUrl = it },
            label = { Text("HTTPS signaling URL") },
            placeholder = { Text("https://host.example:8765") },
            singleLine = true,
            modifier = Modifier.fillMaxWidth(),
            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri),
        )
        OutlinedTextField(
            value = deviceId,
            onValueChange = { deviceId = it },
            label = { Text("Android device ID") },
            singleLine = true,
            modifier = Modifier.fillMaxWidth(),
        )
        OutlinedTextField(
            value = sharedSecret,
            onValueChange = { sharedSecret = it },
            label = { Text("Shared signaling secret (32+ UTF-8 bytes)") },
            singleLine = true,
            modifier = Modifier.fillMaxWidth(),
            visualTransformation = PasswordVisualTransformation(),
        )
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Button(onClick = { onDiscover(signalingUrl, deviceId, sharedSecret) }) {
                Text("Find hosts")
            }
            TextButton(onClick = onDisconnect) { Text("Disconnect / cancel") }
        }
        if (hosts.isNotEmpty()) {
            Text("Available hosts")
            hosts.forEach { id ->
                TextButton(onClick = { hostId = id }) { Text(if (id == hostId) "✓  $id" else id) }
            }
        }
        OutlinedTextField(
            value = hostId,
            onValueChange = { hostId = it },
            label = { Text("Windows host ID") },
            singleLine = true,
            modifier = Modifier.fillMaxWidth(),
        )
        Button(
            enabled = hostId.isNotBlank(),
            onClick = { onConnect(signalingUrl, deviceId, sharedSecret, hostId) },
        ) {
            Text("Request screen streaming")
        }
        Card(modifier = Modifier.fillMaxWidth()) {
            Column(Modifier.padding(12.dp)) {
                Text("Connection: $status", style = MaterialTheme.typography.titleMedium)
                val resolution = if (statistics.width > 0 && statistics.height > 0) {
                    "${statistics.width} × ${statistics.height}"
                } else {
                    "—"
                }
                val rtt = statistics.roundTripMs?.let { "%.1f ms".format(it) } ?: "—"
                Text("Resolution: $resolution    Rendered: %.1f FPS".format(statistics.decodedFps))
                Text("Network RTT: $rtt    Packets lost: ${statistics.packetsLost}")
            }
        }
        if (statistics.width > 0 && statistics.height > 0) {
            val ratio = statistics.width.toFloat() / statistics.height.toFloat()
            AndroidView(
                factory = { renderer.view },
                modifier = Modifier.fillMaxWidth().aspectRatio(ratio.coerceIn(0.4f, 2.5f)),
            )
        } else {
            Box(Modifier.fillMaxWidth().aspectRatio(16f / 9f)) {
                AndroidView(factory = { renderer.view }, modifier = Modifier.fillMaxSize())
            }
        }
        Spacer(Modifier.height(8.dp))
        Text(
            "Signaling requires HTTPS/WSS with a certificate trusted by this Android device. " +
                "Enter the same shared secret on Windows; host streaming starts only after approval.",
            style = MaterialTheme.typography.bodySmall,
        )
    }
}
