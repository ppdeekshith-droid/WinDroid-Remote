package com.windroid.remote

data class StreamStatistics(
    val state: String = "Disconnected",
    val width: Int = 0,
    val height: Int = 0,
    val decodedFps: Double = 0.0,
    val packetsLost: Long = 0,
    val roundTripMs: Double? = null,
)
