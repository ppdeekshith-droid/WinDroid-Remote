package com.windroid.remote

import android.content.Context
import org.json.JSONObject
import org.webrtc.EglBase
import java.util.concurrent.Executors
import java.util.concurrent.ScheduledFuture
import java.util.concurrent.TimeUnit

class ConnectionRepository(
    context: Context,
    private val eglContext: EglBase.Context,
    private val onState: (String) -> Unit,
    private val onHosts: (List<String>) -> Unit,
    private val onStatistics: (StreamStatistics) -> Unit,
    private val onControlAuthorized: (Boolean) -> Unit = {},
) {
    private val appContext = context.applicationContext
    private val scheduler = Executors.newSingleThreadScheduledExecutor()
    private var signaling: SignalingClient? = null
    private var webRtc: WebRtcClient? = null
    private var statsTask: ScheduledFuture<*>? = null
    private var heartbeatTask: ScheduledFuture<*>? = null
    private var renderer: RemoteVideoRenderer? = null
    private var sessionId: String? = null
    private var disposed = false
    private var currentStats = StreamStatistics()

    fun discover(baseUrl: String, deviceId: String, secret: String) {
        val client = makeClient(baseUrl, deviceId, secret) ?: return
        onState("Searching for hosts")
        client.listHosts { result ->
            result.onSuccess { onHosts(it); onState(if (it.isEmpty()) "No Windows hosts online" else "Host list updated") }
                .onFailure { onState("Discovery failed: ${it.message}") }
        }
    }

    fun connect(baseUrl: String, deviceId: String, secret: String, hostId: String, videoRenderer: RemoteVideoRenderer) {
        if (disposed || sessionId != null) return
        val client = makeClient(baseUrl, deviceId, secret) ?: return
        signaling = client
        renderer = videoRenderer
        onState("Requesting host approval")
        client.requestSession(hostId) { result ->
            result.onSuccess { id ->
                sessionId = id
                onState("Waiting for Windows approval")
                client.connectViewer(id, object : SignalingClient.Listener {
                    override fun onMessage(message: JSONObject) = handleSignal(message)
                    override fun onClosed(reason: String) = endSession(reason)
                    override fun onFailure(error: String) = endSession("Signaling failed: $error")
                })
            }.onFailure { endSession("Session request failed: ${it.message}") }
        }
    }

    private var activeIceServers: List<SignalingClient.IceServerSpec> = emptyList()
    private val prefs = appContext.getSharedPreferences("windroid_remote_hosts", Context.MODE_PRIVATE)

    fun getOrCreateDeviceId(): String {
        val existing = prefs.getString("device_uuid", null)
        if (!existing.isNullOrBlank()) return existing
        val newId = "android-" + java.util.UUID.randomUUID().toString().replace("-", "").take(12)
        prefs.edit().putString("device_uuid", newId).apply()
        return newId
    }

    fun getSavedToken(hostId: String): String? {
        return prefs.getString("token_$hostId", null)
    }

    fun saveToken(hostId: String, token: String) {
        prefs.edit().putString("token_$hostId", token).apply()
    }

    fun clearSavedToken(hostId: String) {
        prefs.edit().remove("token_$hostId").apply()
    }

    fun resolveServerUrl(hostId: String, inputUrl: String, onResolved: (String) -> Unit) {
        val trimmed = inputUrl.trim()
        val isAutoOrTunnel = trimmed.isBlank() || trimmed.contains("trycloudflare.com") || trimmed.equals("auto", ignoreCase = true) || trimmed.contains("*")
        if (!isAutoOrTunnel && trimmed.startsWith("http")) {
            onResolved(trimmed)
            return
        }
        onState("Locating PC $hostId...")
        scheduler.execute {
            var finalUrl = if (trimmed.startsWith("http")) trimmed else "https://192.168.31.167:8765"
            try {
                val endpoint = "https://ntfy.sh/windroid-signal-$hostId/json?poll=1"
                val conn = (java.net.URL(endpoint).openConnection() as java.net.HttpURLConnection).apply {
                    connectTimeout = 4000
                    readTimeout = 4000
                }
                if (conn.responseCode == 200) {
                    val body = conn.inputStream.bufferedReader().use { it.readText() }
                    for (line in body.lines()) {
                        val trimmedLine = line.trim()
                        if (trimmedLine.isNotEmpty()) {
                            try {
                                val json = org.json.JSONObject(trimmedLine)
                                val msg = json.optString("message")
                                if (msg.isNotBlank() && msg.startsWith("http")) {
                                    finalUrl = msg.trim()
                                }
                            } catch (_: Exception) {}
                        }
                    }
                }
            } catch (e: Exception) {
                android.util.Log.w("ConnectionRepo", "Auto-discovery failed: ${e.message}")
            }
            onResolved(finalUrl)
        }
    }

    fun connectWithPin(
        baseUrl: String,
        hostId: String,
        pin: String,
        videoRenderer: RemoteVideoRenderer,
        rememberHost: Boolean = true,
    ) {
        if (disposed || sessionId != null) return
        resolveServerUrl(hostId, baseUrl) { resolvedUrl ->
            val deviceId = getOrCreateDeviceId()
            val client = makeClient(resolvedUrl, deviceId, "") ?: return@resolveServerUrl
            signaling = client
            renderer = videoRenderer
            onState("Connecting to PC $hostId...")
            val deviceName = "${android.os.Build.MANUFACTURER} ${android.os.Build.MODEL}"
            client.joinWithPin(hostId, pin, deviceId, deviceName) { result ->
                result.onSuccess { joinRes ->
                    sessionId = joinRes.sessionId
                    activeIceServers = joinRes.iceServers
                    if (rememberHost && !joinRes.authToken.isNullOrBlank()) {
                        saveToken(hostId, joinRes.authToken)
                    }
                    onState("Connecting to screen...")
                    onControlAuthorized(true)
                    client.connectViewer(joinRes.sessionId, object : SignalingClient.Listener {
                        override fun onMessage(message: JSONObject) = handleSignal(message)
                        override fun onClosed(reason: String) = endSession(reason)
                        override fun onFailure(error: String) = endSession("Signaling failed: $error")
                    })
                }.onFailure {
                    endSession(it.message ?: "Connection failed")
                }
            }
        }
    }

    fun connectWithToken(
        baseUrl: String,
        hostId: String,
        token: String,
        videoRenderer: RemoteVideoRenderer,
        onFallbackToPin: () -> Unit,
    ) {
        if (disposed || sessionId != null) return
        resolveServerUrl(hostId, baseUrl) { resolvedUrl ->
            val deviceId = getOrCreateDeviceId()
            val client = makeClient(resolvedUrl, deviceId, "") ?: return@resolveServerUrl
            signaling = client
            renderer = videoRenderer
            onState("Authenticating with saved token...")
            val deviceName = "${android.os.Build.MANUFACTURER} ${android.os.Build.MODEL}"
            client.joinWithToken(hostId, token, deviceId, deviceName) { result ->
                result.onSuccess { joinRes ->
                    sessionId = joinRes.sessionId
                    activeIceServers = joinRes.iceServers
                    onState("Connecting to screen...")
                    onControlAuthorized(true)
                    client.connectViewer(joinRes.sessionId, object : SignalingClient.Listener {
                        override fun onMessage(message: JSONObject) = handleSignal(message)
                        override fun onClosed(reason: String) = endSession(reason)
                        override fun onFailure(error: String) = endSession("Signaling failed: $error")
                    })
                }.onFailure {
                    clearSavedToken(hostId)
                    endSession(it.message ?: "Token authentication failed")
                    onFallbackToPin()
                }
            }
        }
    }

    fun disconnect() {
        endSession("Cancelled")
    }

    fun releaseRenderer() {
        renderer?.release()
        renderer = null
        if (sessionId != null) endSession("Video view closed")
    }

    fun clearRenderer() {
        renderer?.clear()
    }

    fun close() {
        disposed = true
        endSession("Disconnected")
        scheduler.shutdownNow()
    }

    private fun handleSignal(message: JSONObject) {
        val type = message.optString("type")
        android.util.Log.i("WinDroidWebRtc", "handleSignal: type=$type message=$message")
        when (type) {
            "session.pending" -> onState("Waiting for Windows approval")
            "session.approved" -> {
                onState("Approved — connecting")
                startWebRtc()
            }
            "session.rejected" -> endSession("Host denied the request")
            "offer", "answer", "ice_candidate", "heartbeat", "disconnected" -> webRtc?.onSignal(message)
            "error" -> onState("Signaling error: ${message.optString("code")}")
        }
    }

    private fun startWebRtc() {
        if (disposed || webRtc != null) return
        val videoRenderer = renderer ?: run {
            onState("Video renderer is unavailable")
            return
        }
        val currentSignaling = signaling ?: return
        try {
            val connection = WebRtcClient(
                appContext,
                eglContext,
                currentSignaling,
                videoRenderer,
                onState = { state ->
                    onState(state)
                    currentStats = currentStats.copy(state = state)
                    onStatistics(currentStats)
                },
                onNetworkStats = { lost, rtt ->
                    currentStats = currentStats.copy(packetsLost = lost, roundTripMs = rtt)
                    onStatistics(currentStats)
                },
                onFailure = ::endSession,
                onControlState = { auth -> onControlAuthorized(auth) },
                onDetailedStats = { framesRx, framesDec, framesDrop, decoder, trackEnabled, iceState, candidateType ->
                    val r = renderer
                    val vrRx = r?.framesReceived() ?: framesRx
                    val vrRendered = r?.framesRendered() ?: framesDec
                    val renderedFps = r?.renderedFps() ?: currentStats.decodedFps
                    val surfaceState = r?.surfaceState() ?: "None"
                    val rxFirst = r?.firstFrameReceivedMs() ?: 0L
                    val rendFirst = r?.firstFrameRenderedMs() ?: 0L

                    currentStats = currentStats.copy(
                        framesReceived = vrRx,
                        framesDecoded = framesDec,
                        framesRendered = vrRendered,
                        renderedFps = renderedFps,
                        decoderName = decoder,
                        videoTrackEnabled = trackEnabled,
                        surfaceState = surfaceState,
                        firstFrameReceivedMs = rxFirst,
                        firstFrameRenderedMs = rendFirst,
                        rendererDropCount = framesDrop,
                        iceConnectionState = iceState,
                        iceCandidateType = candidateType,
                    )
                    onStatistics(currentStats)

                    android.util.Log.i(
                        "WinDroidPerf",
                        "[Android Metrics] state=${currentStats.state} ice=$iceState ($candidateType) decFps=%.1f rendFps=%.1f rx=$vrRx dec=$framesDec rend=$vrRendered drop=$framesDrop rtt=${currentStats.roundTripMs?.let { "%.1fms".format(it) } ?: "-"} decName=$decoder surface=$surfaceState"
                            .format(currentStats.decodedFps, renderedFps)
                    )
                },
                iceServers = activeIceServers,
            )
            webRtc = connection
            connection.start()
            statsTask = scheduler.scheduleAtFixedRate({ connection.pollStats() }, 1, 1, TimeUnit.SECONDS)
            var heartbeatSequence = 0L
            heartbeatTask = scheduler.scheduleAtFixedRate({
                currentSignaling.send(
                    JSONObject().put("type", "heartbeat").put("sequence", heartbeatSequence++),
                )
            }, 15, 15, TimeUnit.SECONDS)
        } catch (error: Exception) {
            endSession("WebRTC initialization failed: ${error.message}")
        }
    }

    fun sendMouseMove(x: Double, y: Double, dx: Double = 0.0, dy: Double = 0.0, monitorIndex: Int = 0, isRelative: Boolean = false): Boolean {
        val sid = sessionId ?: return false
        val msg = com.windroid.protocol.InputProtocol.createMouseMove(
            sessionId = sid,
            seq = 0,
            x = x,
            y = y,
            dx = dx,
            dy = dy,
            monitorIndex = monitorIndex,
            isRelative = isRelative
        )
        return webRtc?.sendPointer(msg) ?: false
    }

    fun sendMouseButton(button: String, action: String, x: Double, y: Double, monitorIndex: Int = 0): Boolean {
        val sid = sessionId ?: return false
        val msg = com.windroid.protocol.InputProtocol.createMouseButton(
            sessionId = sid,
            seq = 0,
            button = button,
            action = action,
            x = x,
            y = y,
            monitorIndex = monitorIndex
        )
        return webRtc?.sendReliable(msg) ?: false
    }

    fun sendMouseScroll(dx: Double, dy: Double, x: Double = 0.0, y: Double = 0.0, monitorIndex: Int = 0): Boolean {
        val sid = sessionId ?: return false
        val msg = com.windroid.protocol.InputProtocol.createMouseScroll(
            sessionId = sid,
            seq = 0,
            dx = dx,
            dy = dy,
            x = x,
            y = y,
            monitorIndex = monitorIndex
        )
        return webRtc?.sendReliable(msg) ?: false
    }

    fun sendKey(keyCode: Int, action: String, modifiers: Int = 0): Boolean {
        val sid = sessionId ?: return false
        val msg = com.windroid.protocol.InputProtocol.createKey(
            sessionId = sid,
            seq = 0,
            keyCode = keyCode,
            action = action,
            modifiers = modifiers
        )
        return webRtc?.sendReliable(msg) ?: false
    }

    fun sendText(text: String): Boolean {
        val sid = sessionId ?: return false
        val msg = com.windroid.protocol.InputProtocol.createText(
            sessionId = sid,
            seq = 0,
            text = text
        )
        return webRtc?.sendReliable(msg) ?: false
    }

    fun requestControl(): Boolean {
        val sid = sessionId ?: return false
        val msg = com.windroid.protocol.InputProtocol.createControl(
            sessionId = sid,
            seq = 0,
            action = com.windroid.protocol.InputProtocol.CONTROL_REQUEST
        )
        return webRtc?.sendReliable(msg) ?: false
    }

    fun releaseControl(): Boolean {
        val sid = sessionId ?: return false
        val msg = com.windroid.protocol.InputProtocol.createControl(
            sessionId = sid,
            seq = 0,
            action = com.windroid.protocol.InputProtocol.CONTROL_RELEASE
        )
        val res = webRtc?.sendReliable(msg) ?: false
        onControlAuthorized(false)
        return res
    }

    private fun makeClient(baseUrl: String, deviceId: String, secret: String): SignalingClient? {
        if (disposed) return null
        return try {
            val trimmed = baseUrl.trim()
            require(trimmed.startsWith("https://") || trimmed.startsWith("http://")) {
                "Signaling URL must start with https:// (or http:// for testing)"
            }
            SignalingClient(trimmed, deviceId.trim(), secret)
        } catch (error: IllegalArgumentException) {
            onState(error.message ?: "Invalid connection settings")
            null
        }
    }

    @Synchronized
    private fun endSession(reason: String) {
        android.util.Log.w("WinDroidWebRtc", "endSession called with reason: $reason")
        if (sessionId == null && signaling == null && webRtc == null &&
            statsTask == null && heartbeatTask == null) return
        statsTask?.cancel(false)
        statsTask = null
        heartbeatTask?.cancel(false)
        heartbeatTask = null
        webRtc?.close()
        webRtc = null
        renderer?.clear()
        val previousSignaling = signaling
        signaling = null
        sessionId = null
        previousSignaling?.disconnect()
        onControlAuthorized(false)
        currentStats = StreamStatistics(state = reason)
        onStatistics(currentStats)
        onState(reason)
    }
}
