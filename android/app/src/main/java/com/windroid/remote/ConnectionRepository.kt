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

    private fun makeClient(baseUrl: String, deviceId: String, secret: String): SignalingClient? {
        if (disposed) return null
        return try {
            require(baseUrl.startsWith("https://")) {
                "Use an HTTPS signaling URL (WSS is used for WebSocket sessions)"
            }
            SignalingClient(baseUrl, deviceId.trim(), secret)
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
        currentStats = StreamStatistics(state = reason)
        onStatistics(currentStats)
        onState(reason)
    }
}
