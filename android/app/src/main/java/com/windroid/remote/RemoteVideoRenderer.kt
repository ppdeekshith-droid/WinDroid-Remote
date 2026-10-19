package com.windroid.remote

import android.content.Context
import android.os.SystemClock
import org.webrtc.EglBase
import org.webrtc.SurfaceViewRenderer
import org.webrtc.VideoFrame
import org.webrtc.VideoSink

class RemoteVideoRenderer(
    context: Context,
    eglContext: EglBase.Context,
    private val onFrame: (width: Int, height: Int, fps: Double) -> Unit,
) : VideoSink {
    val view = SurfaceViewRenderer(context)

    private var frames = 0
    private var intervalStartMs = SystemClock.elapsedRealtime()
    private var lastFrameAtMs = 0L

    init {
        view.init(eglContext, null)
        view.setEnableHardwareScaler(true)
        view.setScalingType(org.webrtc.RendererCommon.ScalingType.SCALE_ASPECT_FIT)
        view.setMirror(false)
    }

    @Synchronized
    override fun onFrame(frame: VideoFrame) {
        val now = SystemClock.elapsedRealtime()
        frames += 1
        lastFrameAtMs = now
        if (now - intervalStartMs >= 1000) {
            onFrame(frame.buffer.width, frame.buffer.height, frames * 1000.0 / (now - intervalStartMs))
            frames = 0
            intervalStartMs = now
        }
        view.onFrame(frame)
    }

    fun lastFrameTimestampMs(): Long = synchronized(this) { lastFrameAtMs }

    fun clear() {
        view.clearImage()
        synchronized(this) {
            frames = 0
            lastFrameAtMs = 0L
            intervalStartMs = SystemClock.elapsedRealtime()
        }
    }

    fun release() {
        view.release()
    }
}
