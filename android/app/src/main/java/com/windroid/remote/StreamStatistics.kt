package com.windroid.remote

data class StreamStatistics(
    val state: String = "Disconnected",
    val width: Int = 0,
    val height: Int = 0,
    val decodedFps: Double = 0.0,
    val renderedFps: Double = 0.0,
    val framesReceived: Long = 0,
    val framesDecoded: Long = 0,
    val framesRendered: Long = 0,
    val packetsLost: Long = 0,
    val roundTripMs: Double? = null,
    val decoderName: String? = null,
    val videoTrackEnabled: Boolean = false,
    val surfaceState: String = "None",
    val firstFrameReceivedMs: Long = 0,
    val firstFrameRenderedMs: Long = 0,
    val rendererDropCount: Long = 0,
    val iceConnectionState: String = "None",
    val iceCandidateType: String = "Direct",
)
