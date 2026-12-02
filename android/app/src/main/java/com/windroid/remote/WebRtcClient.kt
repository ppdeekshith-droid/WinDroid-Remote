package com.windroid.remote

import android.content.Context
import org.json.JSONObject
import org.webrtc.DataChannel
import org.webrtc.DefaultVideoDecoderFactory
import org.webrtc.DefaultVideoEncoderFactory
import org.webrtc.EglBase
import org.webrtc.IceCandidate
import org.webrtc.MediaConstraints
import org.webrtc.PeerConnection
import org.webrtc.PeerConnectionFactory
import org.webrtc.RtpTransceiver
import org.webrtc.SdpObserver
import org.webrtc.SessionDescription
import org.webrtc.VideoTrack
import java.nio.ByteBuffer
import java.util.concurrent.atomic.AtomicBoolean

private const val MAX_PENDING_CANDIDATES = 128

class WebRtcClient(
    context: Context,
    private val eglContext: EglBase.Context,
    private val signaling: SignalingClient,
    private val renderer: RemoteVideoRenderer,
    private val onState: (String) -> Unit,
    private val onNetworkStats: (packetsLost: Long, roundTripMs: Double?) -> Unit,
    private val onFailure: (String) -> Unit,
    private val onControlState: (Boolean) -> Unit = {},
    private val onDetailedStats: (framesReceived: Long, framesDecoded: Long, framesDropped: Long, decoder: String?, trackEnabled: Boolean, iceState: String, candidateType: String) -> Unit = { _, _, _, _, _, _, _ -> },
    private val iceServers: List<SignalingClient.IceServerSpec> = emptyList(),
) {
    private val appContext = context.applicationContext
    private val closed = AtomicBoolean(false)
    private var peerConnection: PeerConnection? = null
    private var factory: PeerConnectionFactory? = null
    private var remoteDescriptionSet = false
    private val pendingCandidates = mutableListOf<IceCandidate>()
    private var remoteVideoTrack: VideoTrack? = null
    private var reliableChannel: DataChannel? = null
    private var pointerChannel: DataChannel? = null
    private var reliableSeq = 0L
    private var pointerSeq = 0L
    private var candidateType: String = "Direct"

    fun start() {
        if (closed.get() || peerConnection != null) return
        try {
            PeerConnectionFactory.initialize(
                PeerConnectionFactory.InitializationOptions.builder(appContext).createInitializationOptions(),
            )
            factory = PeerConnectionFactory.builder()
                .setVideoEncoderFactory(DefaultVideoEncoderFactory(eglContext, true, true))
                .setVideoDecoderFactory(DefaultVideoDecoderFactory(eglContext))
                .createPeerConnectionFactory()
            val resolvedIceServers = if (iceServers.isNotEmpty()) {
                iceServers.flatMap { spec ->
                    spec.urls.map { url ->
                        val b = PeerConnection.IceServer.builder(url)
                        if (!spec.username.isNullOrBlank()) b.setUsername(spec.username)
                        if (!spec.credential.isNullOrBlank()) b.setPassword(spec.credential)
                        b.createIceServer()
                    }
                }
            } else {
                listOf(
                    PeerConnection.IceServer.builder("stun:stun.l.google.com:19302").createIceServer(),
                    PeerConnection.IceServer.builder("turn:openrelay.metered.ca:80")
                        .setUsername("openrelay")
                        .setPassword("openrelay")
                        .createIceServer(),
                    PeerConnection.IceServer.builder("turn:openrelay.metered.ca:443")
                        .setUsername("openrelay")
                        .setPassword("openrelay")
                        .createIceServer(),
                    PeerConnection.IceServer.builder("turns:openrelay.metered.ca:443?transport=tcp")
                        .setUsername("openrelay")
                        .setPassword("openrelay")
                        .createIceServer(),
                )
            }
            val configuration = PeerConnection.RTCConfiguration(resolvedIceServers).apply {
                sdpSemantics = PeerConnection.SdpSemantics.UNIFIED_PLAN
                continualGatheringPolicy = PeerConnection.ContinualGatheringPolicy.GATHER_CONTINUALLY
                tcpCandidatePolicy = PeerConnection.TcpCandidatePolicy.ENABLED
                candidateNetworkPolicy = PeerConnection.CandidateNetworkPolicy.ALL
            }
            peerConnection = factory!!.createPeerConnection(configuration, observer)
                ?: error("WebRTC PeerConnection could not be created")
            val transceiver = peerConnection!!.addTransceiver(
                org.webrtc.MediaStreamTrack.MediaType.MEDIA_TYPE_VIDEO,
                RtpTransceiver.RtpTransceiverInit(RtpTransceiver.RtpTransceiverDirection.RECV_ONLY),
            ) ?: error("Video receiver could not be created")
            val videoCodecs = factory!!.getRtpReceiverCapabilities(
                org.webrtc.MediaStreamTrack.MediaType.MEDIA_TYPE_VIDEO,
            )
            val h264Codecs = videoCodecs.codecs.filter { it.name.equals("H264", ignoreCase = true) }
            if (h264Codecs.none { it.name.equals("H264", ignoreCase = true) }) {
                error("This WebRTC build does not expose H.264")
            }
            val h264PayloadTypes = h264Codecs.mapNotNull { it.preferredPayloadType }.toSet()
            val h264Preferences = videoCodecs.codecs.filter { codec ->
                codec.name.equals("H264", ignoreCase = true) ||
                    (codec.name.equals("rtx", ignoreCase = true) &&
                        codec.parameters["apt"]?.toIntOrNull() in h264PayloadTypes)
            }
            transceiver.setCodecPreferences(h264Preferences)
            (transceiver.receiver.track() as? VideoTrack)?.let(::attachVideo)

            val reliableInit = DataChannel.Init().apply {
                ordered = true
            }
            reliableChannel = peerConnection!!.createDataChannel("input_reliable", reliableInit)
            reliableChannel?.registerObserver(object : DataChannel.Observer {
                override fun onBufferedAmountChange(previousAmount: Long) {}
                override fun onStateChange() {
                    android.util.Log.i("WinDroidWebRtc", "input_reliable state=${reliableChannel?.state()}")
                }
                override fun onMessage(buffer: DataChannel.Buffer) {
                    try {
                        val data = ByteArray(buffer.data.remaining())
                        buffer.data.get(data)
                        val text = String(data, Charsets.UTF_8)
                        val json = JSONObject(text)
                        if (json.optString("type") == com.windroid.protocol.InputProtocol.TYPE_CONTROL) {
                            val act = json.optString("act")
                            if (act == com.windroid.protocol.InputProtocol.CONTROL_GRANTED) {
                                onControlState(true)
                            } else if (act == com.windroid.protocol.InputProtocol.CONTROL_REVOKED) {
                                onControlState(false)
                            }
                        }
                    } catch (e: Exception) {
                        android.util.Log.w("WinDroidWebRtc", "Error parsing data channel message", e)
                    }
                }
            })

            val pointerInit = DataChannel.Init().apply {
                ordered = false
                maxRetransmits = 0
            }
            pointerChannel = peerConnection!!.createDataChannel("input_pointer", pointerInit)
            pointerChannel?.registerObserver(object : DataChannel.Observer {
                override fun onBufferedAmountChange(previousAmount: Long) {}
                override fun onStateChange() {
                    android.util.Log.i("WinDroidWebRtc", "input_pointer state=${pointerChannel?.state()}")
                }
                override fun onMessage(buffer: DataChannel.Buffer) {}
            })

            onState("Creating offer")
            android.util.Log.i("WinDroidWebRtc", "Creating offer with H.264 preferences count=${h264Preferences.size}...")
            peerConnection!!.createOffer(offerObserver, MediaConstraints())
        } catch (error: Exception) {
            android.util.Log.e("WinDroidWebRtc", "WebRTC initialization failed", error)
            fail("WebRTC initialization failed: ${error.message ?: "unknown error"}")
        }
    }

    fun onSignal(message: JSONObject) {
        when (message.optString("type")) {
            "answer" -> setRemoteDescription(SessionDescription.Type.ANSWER, message.optString("sdp"))
            "ice_candidate" -> {
                val candidate = IceCandidate(
                    message.optString("sdp_mid").ifEmpty { null },
                    message.optInt("sdp_mline_index"),
                    message.optString("candidate"),
                )
                var overflow = false
                synchronized(pendingCandidates) {
                    if (remoteDescriptionSet) peerConnection?.addIceCandidate(candidate)
                    else if (pendingCandidates.size < MAX_PENDING_CANDIDATES) pendingCandidates.add(candidate)
                    else overflow = true
                }
                if (overflow) {
                    onState("Too many ICE candidates arrived before the answer")
                    close()
                }
            }
            "disconnected", "session.rejected" -> {
                onState(message.optString("reason", "Session ended"))
                close()
            }
            "heartbeat" -> Unit
        }
    }

    fun pollStats() {
        if (closed.get()) return
        val pc = peerConnection ?: return
        try {
            pc.getStats { report ->
                if (closed.get()) return@getStats
                try {
                    var packetsLost = 0L
                    var roundTripMs: Double? = null
                    var framesRx = 0L
                    var framesDec = 0L
                    var framesDrop = 0L
                    var decoder: String? = null
                    report.statsMap.values.forEach { stat ->
                        val values = stat.members
                        if (stat.type == "inbound-rtp" && values["kind"] == "video") {
                            packetsLost += (values["packetsLost"] as? Number)?.toLong() ?: 0L
                            framesRx = (values["framesReceived"] as? Number)?.toLong() ?: framesRx
                            framesDec = (values["framesDecoded"] as? Number)?.toLong() ?: framesDec
                            framesDrop = (values["framesDropped"] as? Number)?.toLong() ?: framesDrop
                            decoder = values["decoderImplementation"] as? String ?: decoder
                        }
                        if (stat.type == "candidate-pair" && values["state"] == "succeeded" && values["nominated"] == true) {
                            roundTripMs = (values["currentRoundTripTime"] as? Number)?.toDouble()?.times(1000.0)
                        }
                    }
                    onNetworkStats(packetsLost, roundTripMs)
                    val trackEnabled = try { remoteVideoTrack?.enabled() ?: false } catch (_: Exception) { false }
                    val iceState = try { peerConnection?.iceConnectionState()?.name ?: "None" } catch (_: Exception) { "None" }
                    onDetailedStats(framesRx, framesDec, framesDrop, decoder, trackEnabled, iceState, candidateType)
                } catch (_: Exception) {}
            }
        } catch (_: Exception) {}
    }

    fun close() {
        if (!closed.compareAndSet(false, true)) return
        releaseResources()
        onState("Disconnected")
    }

    private fun fail(reason: String) {
        android.util.Log.e("WinDroidWebRtc", "FAIL called with reason: $reason")
        if (!closed.compareAndSet(false, true)) return
        releaseResources()
        onFailure(reason)
    }

    fun sendReliable(message: JSONObject): Boolean {
        val ch = reliableChannel ?: return false
        if (ch.state() != DataChannel.State.OPEN) return false
        if (ch.bufferedAmount() > 64 * 1024) return false
        return try {
            synchronized(this) {
                message.put("seq", ++reliableSeq)
            }
            val bytes = message.toString().toByteArray(Charsets.UTF_8)
            val buf = DataChannel.Buffer(ByteBuffer.wrap(bytes), false)
            ch.send(buf)
        } catch (e: Exception) {
            false
        }
    }

    fun sendPointer(message: JSONObject): Boolean {
        val ch = pointerChannel ?: return false
        if (ch.state() != DataChannel.State.OPEN) return false
        if (ch.bufferedAmount() > 16 * 1024) return false
        return try {
            synchronized(this) {
                message.put("seq", ++pointerSeq)
            }
            val bytes = message.toString().toByteArray(Charsets.UTF_8)
            val buf = DataChannel.Buffer(ByteBuffer.wrap(bytes), false)
            ch.send(buf)
        } catch (e: Exception) {
            false
        }
    }

    private fun releaseResources() {
        synchronized(pendingCandidates) { pendingCandidates.clear() }
        try {
            reliableChannel?.unregisterObserver()
            reliableChannel?.close()
            reliableChannel?.dispose()
        } catch (_: Exception) {}
        reliableChannel = null
        try {
            pointerChannel?.unregisterObserver()
            pointerChannel?.close()
            pointerChannel?.dispose()
        } catch (_: Exception) {}
        pointerChannel = null
        try {
            remoteVideoTrack?.removeSink(renderer)
        } catch (_: Exception) {}
        remoteVideoTrack = null
        peerConnection?.close()
        peerConnection?.dispose()
        peerConnection = null
        factory?.dispose()
        factory = null
    }

    private fun setRemoteDescription(type: SessionDescription.Type, sdp: String) {
        val normalized = sdp.replace("\r\n", "\n").replace("\r", "\n")
            .split("\n")
            .filter { it.isNotBlank() }
            .joinToString("\r\n", postfix = "\r\n")
        android.util.Log.i("WinDroidWebRtc", "setRemoteDescription type=$type sdpLength=${normalized.length}")
        val pc = peerConnection ?: return
        pc.setRemoteDescription(object : SdpObserver {
            override fun onSetSuccess() {
                android.util.Log.i("WinDroidWebRtc", "setRemoteDescription succeeded")
                synchronized(pendingCandidates) {
                    remoteDescriptionSet = true
                    pendingCandidates.forEach(pc::addIceCandidate)
                    pendingCandidates.clear()
                }
                pc.transceivers.forEach { t ->
                    (t.receiver.track() as? VideoTrack)?.let(::attachVideo)
                }
                pc.receivers.forEach { r ->
                    (r.track() as? VideoTrack)?.let(::attachVideo)
                }
            }
            override fun onSetFailure(error: String?) {
                android.util.Log.e("WinDroidWebRtc", "setRemoteDescription failed: $error")
                fail("Remote SDP rejected: $error")
            }
            override fun onCreateSuccess(description: SessionDescription?) = Unit
            override fun onCreateFailure(error: String?) = fail("Remote SDP failure: $error")
        }, SessionDescription(type, normalized))
    }

    private val offerObserver = object : SdpObserver {
        override fun onCreateSuccess(description: SessionDescription) {
            android.util.Log.i("WinDroidWebRtc", "Offer created successfully, setting local description...")
            peerConnection?.setLocalDescription(object : SdpObserver {
                override fun onSetSuccess() {
                    android.util.Log.i("WinDroidWebRtc", "Local description set successfully, sending offer via signaling...")
                    if (!signaling.send(JSONObject().put("type", "offer").put("sdp", description.description))) {
                        fail("Signaling connection closed while sending the SDP offer")
                    } else onState("Waiting for host answer")
                }
                override fun onSetFailure(error: String?) {
                    android.util.Log.e("WinDroidWebRtc", "setLocalDescription failed: $error")
                    fail("Local SDP failed: $error")
                }
                override fun onCreateSuccess(description: SessionDescription?) = Unit
                override fun onCreateFailure(error: String?) = fail("Offer failed: $error")
            }, description)
        }
        override fun onSetSuccess() = Unit
        override fun onCreateFailure(error: String?) {
            android.util.Log.e("WinDroidWebRtc", "createOffer failed: $error")
            fail("Offer failed: $error")
        }
        override fun onSetFailure(error: String?) = fail("Local SDP failed: $error")
    }

    private val observer = object : PeerConnection.Observer {
        override fun onSignalingChange(state: PeerConnection.SignalingState) = Unit
        override fun onIceConnectionChange(state: PeerConnection.IceConnectionState) {
            android.util.Log.i("WinDroidWebRtc", "onIceConnectionChange: $state")
            when (state) {
                PeerConnection.IceConnectionState.CONNECTED, PeerConnection.IceConnectionState.COMPLETED -> onState("Connected")
                PeerConnection.IceConnectionState.CHECKING -> onState("Connecting")
                PeerConnection.IceConnectionState.DISCONNECTED -> {
                    onState("Connection interrupted — Attempting reconnect")
                    if (!closed.get()) peerConnection?.restartIce()
                }
                PeerConnection.IceConnectionState.FAILED -> {
                    onState("Reconnecting via ICE relay...")
                    if (!closed.get()) peerConnection?.restartIce()
                }
                PeerConnection.IceConnectionState.CLOSED -> onState("Disconnected")
                else -> onState(state.name)
            }
        }
        override fun onIceConnectionReceivingChange(receiving: Boolean) = Unit
        override fun onIceGatheringChange(state: PeerConnection.IceGatheringState) = Unit
        override fun onIceCandidate(candidate: IceCandidate) {
            val candidateStr = candidate.sdp
            if (candidateStr.contains("typ relay", ignoreCase = true)) {
                candidateType = "Relay (TURN)"
            } else if (candidateStr.contains("typ srflx", ignoreCase = true) && candidateType != "Relay (TURN)") {
                candidateType = "STUN (srflx)"
            } else if (candidateStr.contains("typ host", ignoreCase = true) && candidateType == "Direct") {
                candidateType = "Direct (Host)"
            }
            signaling.send(
                JSONObject()
                    .put("type", "ice_candidate")
                    .put("candidate", candidate.sdp)
                    .put("sdp_mid", candidate.sdpMid)
                    .put("sdp_mline_index", candidate.sdpMLineIndex),
            )
        }
        override fun onIceCandidatesRemoved(candidates: Array<out IceCandidate>) = Unit
        override fun onAddStream(stream: org.webrtc.MediaStream) = Unit
        override fun onRemoveStream(stream: org.webrtc.MediaStream) = Unit
        override fun onDataChannel(channel: org.webrtc.DataChannel) = channel.dispose()
        override fun onRenegotiationNeeded() = Unit
        override fun onAddTrack(receiver: org.webrtc.RtpReceiver, mediaStreams: Array<out org.webrtc.MediaStream>) {
            (receiver.track() as? VideoTrack)?.let(::attachVideo)
        }
        override fun onTrack(transceiver: RtpTransceiver) {
            (transceiver.receiver.track() as? VideoTrack)?.let(::attachVideo)
        }
        override fun onConnectionChange(newState: PeerConnection.PeerConnectionState) {
            if (newState == PeerConnection.PeerConnectionState.FAILED) fail("Peer connection failed")
        }
    }

    private fun attachVideo(track: VideoTrack) {
        android.util.Log.i("WinDroidWebRtc", "attachVideo: trackId=${track.id()} state=${track.state()} enabled=${track.enabled()}")
        if (remoteVideoTrack == track) return
        android.util.Log.i("WinDroidWebRtc", "Attaching new remote video track: ${track.id()}")
        try {
            remoteVideoTrack?.removeSink(renderer)
        } catch (_: Exception) {}
        remoteVideoTrack = track
        track.setEnabled(true)
        track.addSink(renderer)
        onState("Receiving video")
    }
}
