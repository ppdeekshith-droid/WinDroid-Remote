package com.windroid.remote

import android.content.Context
import org.json.JSONObject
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
) {
    private val appContext = context.applicationContext
    private val closed = AtomicBoolean(false)
    private var peerConnection: PeerConnection? = null
    private var factory: PeerConnectionFactory? = null
    private var remoteDescriptionSet = false
    private val pendingCandidates = mutableListOf<IceCandidate>()
    private var remoteVideoTrack: VideoTrack? = null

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
            val configuration = PeerConnection.RTCConfiguration(emptyList()).apply {
                sdpSemantics = PeerConnection.SdpSemantics.UNIFIED_PLAN
                continualGatheringPolicy = PeerConnection.ContinualGatheringPolicy.GATHER_CONTINUALLY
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
        peerConnection?.getStats { report ->
            var packetsLost = 0L
            var roundTripMs: Double? = null
            report.statsMap.values.forEach { stat ->
                val values = stat.members
                if (stat.type == "inbound-rtp" && values["kind"] == "video") {
                    packetsLost += (values["packetsLost"] as? Number)?.toLong() ?: 0L
                }
                if (stat.type == "candidate-pair" && values["state"] == "succeeded" && values["nominated"] == true) {
                    roundTripMs = (values["currentRoundTripTime"] as? Number)?.toDouble()?.times(1000.0)
                }
            }
            onNetworkStats(packetsLost, roundTripMs)
        }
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

    private fun releaseResources() {
        synchronized(pendingCandidates) { pendingCandidates.clear() }
        remoteVideoTrack?.removeSink(renderer)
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
            onState(
                when (state) {
                    PeerConnection.IceConnectionState.CONNECTED, PeerConnection.IceConnectionState.COMPLETED -> "Connected"
                    PeerConnection.IceConnectionState.CHECKING -> "Connecting"
                    PeerConnection.IceConnectionState.DISCONNECTED -> "Connection interrupted"
                    PeerConnection.IceConnectionState.FAILED -> {
                        fail("ICE connection failed")
                        "Connection failed"
                    }
                    PeerConnection.IceConnectionState.CLOSED -> "Disconnected"
                    else -> state.name
                },
            )
        }
        override fun onIceConnectionReceivingChange(receiving: Boolean) = Unit
        override fun onIceGatheringChange(state: PeerConnection.IceGatheringState) = Unit
        override fun onIceCandidate(candidate: IceCandidate) {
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
        remoteVideoTrack?.removeSink(renderer)
        remoteVideoTrack = track
        track.addSink(renderer)
        onState("Receiving video")
    }
}
