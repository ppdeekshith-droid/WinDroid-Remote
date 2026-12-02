package com.windroid.remote

import android.content.Context
import android.os.SystemClock
import android.util.Log
import android.view.SurfaceHolder
import android.view.ViewGroup
import org.webrtc.EglBase
import org.webrtc.RendererCommon
import org.webrtc.SurfaceViewRenderer
import org.webrtc.VideoFrame
import org.webrtc.VideoSink
import java.util.concurrent.atomic.AtomicBoolean

private const val TAG = "WinDroidRenderer"

class RemoteVideoRenderer(
    context: Context,
    private val eglContext: EglBase.Context,
    private val onFrame: (width: Int, height: Int, fps: Double) -> Unit,
) : VideoSink, RendererCommon.RendererEvents, SurfaceHolder.Callback {

    val view = SurfaceViewRenderer(context)

    @Volatile
    private var isInitialized = false
    private val isReleasing = AtomicBoolean(false)

    private var framesReceivedCount = 0L
    private var framesRenderedCount = 0L
    private var intervalFrames = 0
    private var intervalStartMs = SystemClock.elapsedRealtime()
    private var lastFrameAtMs = 0L
    private var firstFrameReceivedAtMs = 0L
    private var firstFrameRenderedAtMs = 0L
    private var currentWidth = 0
    private var currentHeight = 0
    private var currentFps = 0.0

    @Volatile
    private var currentSurfaceState = "Uninitialized"

    init {
        initSurfaceView()
    }

    @Synchronized
    fun initSurfaceView() {
        if (isInitialized) return
        Log.i(TAG, "Initializing SurfaceViewRenderer with EGL context")
        try {
            view.init(eglContext, this)
            view.setEnableHardwareScaler(false)
            view.setScalingType(RendererCommon.ScalingType.SCALE_ASPECT_FIT)
            view.setMirror(false)
            view.setZOrderMediaOverlay(true)
            view.keepScreenOn = true
            view.holder.addCallback(this)
            isInitialized = true
            currentSurfaceState = "Initialized"
            Log.i(TAG, "SurfaceViewRenderer successfully initialized with media overlay")
        } catch (e: Exception) {
            Log.e(TAG, "SurfaceViewRenderer init failed", e)
        }
    }

    fun setScalingType(type: RendererCommon.ScalingType) {
        try {
            view.setScalingType(type)
        } catch (e: Exception) {
            Log.e(TAG, "Failed to update scaling type", e)
        }
    }

    override fun onFrame(frame: VideoFrame) {
        if (!isInitialized || isReleasing.get()) return
        val now = SystemClock.elapsedRealtime()
        val fw: Int
        val fh: Int
        var notifyFirst = false
        var notifyInterval = false
        var fpsSnapshot = 0.0
        synchronized(this) {
            framesReceivedCount += 1
            intervalFrames += 1
            lastFrameAtMs = now
            fw = frame.buffer.width
            fh = frame.buffer.height
            if (firstFrameReceivedAtMs == 0L) {
                firstFrameReceivedAtMs = now
                currentWidth = fw
                currentHeight = fh
                notifyFirst = true
            }
            if (now - intervalStartMs >= 1000) {
                val elapsedSec = (now - intervalStartMs) / 1000.0
                currentFps = intervalFrames / elapsedSec
                currentWidth = fw
                currentHeight = fh
                fpsSnapshot = currentFps
                intervalFrames = 0
                intervalStartMs = now
                notifyInterval = true
            }
        }
        if (notifyFirst) {
            Log.i(TAG, "First video frame received: ${fw}x${fh} at ${now}ms")
            onFrame(fw, fh, 0.0)
        } else if (notifyInterval) {
            onFrame(fw, fh, fpsSnapshot)
        }
        if (isInitialized && !isReleasing.get()) {
            try {
                view.onFrame(frame)
            } catch (e: Exception) {
                Log.w(TAG, "view.onFrame ignored during release/state change: ${e.message}")
            }
        }
    }

    // --- RendererCommon.RendererEvents ---
    override fun onFirstFrameRendered() {
        firstFrameRenderedAtMs = SystemClock.elapsedRealtime()
        Log.i(TAG, "onFirstFrameRendered at ${firstFrameRenderedAtMs}ms (latency from first rx: ${firstFrameRenderedAtMs - firstFrameReceivedAtMs}ms)")
    }

    override fun onFrameResolutionChanged(videoWidth: Int, videoHeight: Int, rotation: Int) {
        Log.i(TAG, "onFrameResolutionChanged: ${videoWidth}x${videoHeight}, rot=$rotation")
        currentWidth = videoWidth
        currentHeight = videoHeight
        onFrame(videoWidth, videoHeight, currentFps)
    }

    // --- SurfaceHolder.Callback ---
    override fun surfaceCreated(holder: SurfaceHolder) {
        currentSurfaceState = "Created"
        Log.i(TAG, "SurfaceHolder.Callback: surfaceCreated, holder=$holder")
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        currentSurfaceState = "Changed(${width}x${height})"
        Log.i(TAG, "SurfaceHolder.Callback: surfaceChanged format=$format, size=${width}x$height")
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        currentSurfaceState = "Destroyed"
        Log.i(TAG, "SurfaceHolder.Callback: surfaceDestroyed")
    }

    // --- Lifecycle & Diagnostics ---
    fun detachFromParent() {
        (view.parent as? ViewGroup)?.removeView(view)
    }

    fun lastFrameTimestampMs(): Long = synchronized(this) { lastFrameAtMs }
    fun firstFrameReceivedMs(): Long = synchronized(this) { firstFrameReceivedAtMs }
    fun firstFrameRenderedMs(): Long = synchronized(this) { firstFrameRenderedAtMs }
    fun framesReceived(): Long = synchronized(this) { framesReceivedCount }
    fun framesRendered(): Long = synchronized(this) { framesRenderedCount }
    fun surfaceState(): String = currentSurfaceState
    fun renderedFps(): Double = synchronized(this) { currentFps }

    fun clear() {
        Log.i(TAG, "Clearing video surface")
        if (isInitialized && !isReleasing.get()) {
            try {
                view.clearImage()
            } catch (_: Exception) {}
        }
        synchronized(this) {
            intervalFrames = 0
            lastFrameAtMs = 0L
            intervalStartMs = SystemClock.elapsedRealtime()
        }
    }

    fun release() {
        if (!isReleasing.compareAndSet(false, true)) return
        if (!isInitialized) return
        isInitialized = false
        Log.i(TAG, "Releasing SurfaceViewRenderer")
        try {
            view.holder.removeCallback(this)
            view.release()
            currentSurfaceState = "Released"
        } catch (e: Exception) {
            Log.e(TAG, "Error releasing SurfaceViewRenderer", e)
        }
    }
}
