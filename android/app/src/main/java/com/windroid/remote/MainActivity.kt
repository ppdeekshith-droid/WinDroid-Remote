package com.windroid.remote

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.os.PowerManager
import android.util.Log
import android.view.ViewGroup
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.BackHandler
import androidx.activity.compose.setContent
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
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
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import com.windroid.protocol.InputProtocol
import org.webrtc.EglBase
import kotlin.math.hypot

private const val TAG = "WinDroidActivity"

enum class ControlMode {
    DIRECT_TOUCH,
    TOUCHPAD,
}

class MainActivity : ComponentActivity() {
    private lateinit var egl: EglBase
    private lateinit var renderer: RemoteVideoRenderer
    private lateinit var repository: ConnectionRepository
    private var status by mutableStateOf("Disconnected")
    private var statistics by mutableStateOf(StreamStatistics())
    private var isControlAuthorized by mutableStateOf(false)
    private var isFullScreenRemote by mutableStateOf(false)
    private var isLandscape by mutableStateOf(true)
    private val hosts = mutableStateListOf<String>()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        logPowerAndLifecycle("onCreate")
        egl = EglBase.create()
        renderer = RemoteVideoRenderer(this, egl.eglBaseContext) { width, height, fps ->
            runOnUiThread {
                statistics = statistics.copy(width = width, height = height, decodedFps = fps)
            }
        }
        repository = ConnectionRepository(
            this,
            egl.eglBaseContext,
            onState = { value ->
                runOnUiThread {
                    status = value
                    if (value == "Receiving video" || value == "Approved — connecting") {
                        isFullScreenRemote = true
                    } else if (value.contains("Disconnected", ignoreCase = true) ||
                               value.contains("Cancelled", ignoreCase = true) ||
                               value.contains("failed", ignoreCase = true) ||
                               value.contains("denied", ignoreCase = true)) {
                        isFullScreenRemote = false
                        isControlAuthorized = false
                    }
                }
            },
            onHosts = { found -> runOnUiThread { hosts.clear(); hosts.addAll(found) } },
            onStatistics = { value -> runOnUiThread { statistics = value } },
            onControlAuthorized = { auth -> runOnUiThread { isControlAuthorized = auth } },
        )
        setContent {
            LaunchedEffect(isFullScreenRemote, isLandscape) {
                val controller = androidx.core.view.WindowCompat.getInsetsController(window, window.decorView)
                if (isFullScreenRemote) {
                    window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                    Log.i(TAG, "FLAG_KEEP_SCREEN_ON applied")
                    requestedOrientation = if (isLandscape) {
                        android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
                    } else {
                        android.content.pm.ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
                    }
                    controller.systemBarsBehavior = androidx.core.view.WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
                    controller.hide(androidx.core.view.WindowInsetsCompat.Type.systemBars())
                } else {
                    window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                    Log.i(TAG, "FLAG_KEEP_SCREEN_ON cleared")
                    requestedOrientation = android.content.pm.ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
                    controller.show(androidx.core.view.WindowInsetsCompat.Type.systemBars())
                }
            }
            MaterialTheme {
                BackHandler(enabled = isFullScreenRemote) {
                    isFullScreenRemote = false
                    isControlAuthorized = false
                    repository.disconnect()
                }
                if (isFullScreenRemote) {
                    RemoteDesktopScreen(
                        status = status,
                        statistics = statistics,
                        isControlAuthorized = isControlAuthorized,
                        renderer = renderer,
                        repository = repository,
                        onDisconnect = {
                            isFullScreenRemote = false
                            repository.disconnect()
                        },
                        onToggleOrientation = {
                            isLandscape = !isLandscape
                        },
                    )
                } else {
                    ConnectionScreen(
                        status = status,
                        statistics = statistics,
                        isControlAuthorized = isControlAuthorized,
                        onConnectPin = { url, hostId, pin, remember ->
                            repository.connectWithPin(url, hostId, pin, renderer, remember)
                        },
                        onConnectToken = { url, hostId, token, onFallback ->
                            repository.connectWithToken(url, hostId, token, renderer, onFallback)
                        },
                        getSavedToken = repository::getSavedToken,
                        clearSavedToken = repository::clearSavedToken,
                        onDisconnect = repository::disconnect,
                        onEnterFullScreen = { isFullScreenRemote = true },
                    )
                }
            }
        }
    }

    override fun onStart() {
        super.onStart()
        logPowerAndLifecycle("onStart")
    }

    override fun onResume() {
        super.onResume()
        logPowerAndLifecycle("onResume")
        if (isFullScreenRemote) {
            window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        }
    }

    override fun onPause() {
        super.onPause()
        logPowerAndLifecycle("onPause")
    }

    override fun onStop() {
        super.onStop()
        logPowerAndLifecycle("onStop")
    }

    override fun onDestroy() {
        logPowerAndLifecycle("onDestroy")
        window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        repository.close()
        renderer.release()
        egl.release()
        super.onDestroy()
    }

    private fun logPowerAndLifecycle(event: String) {
        val pm = getSystemService(Context.POWER_SERVICE) as? PowerManager
        val isInteractive = pm?.isInteractive ?: false
        Log.i(TAG, "Activity $event: isInteractive=$isInteractive, isFullScreenRemote=$isFullScreenRemote, status=$status")
    }
}

private fun mapToNormalized(
    touchX: Float,
    touchY: Float,
    viewWidth: Int,
    viewHeight: Int,
    videoWidth: Int,
    videoHeight: Int,
): Pair<Double, Double> {
    if (viewWidth <= 0 || viewHeight <= 0 || videoWidth <= 0 || videoHeight <= 0) {
        return Pair(0.5, 0.5)
    }
    val videoAspect = videoWidth.toFloat() / videoHeight.toFloat()
    val viewAspect = viewWidth.toFloat() / viewHeight.toFloat()
    val renderedWidth: Float
    val renderedHeight: Float
    val offsetX: Float
    val offsetY: Float
    if (viewAspect > videoAspect) {
        renderedHeight = viewHeight.toFloat()
        renderedWidth = renderedHeight * videoAspect
        offsetX = (viewWidth - renderedWidth) / 2f
        offsetY = 0f
    } else {
        renderedWidth = viewWidth.toFloat()
        renderedHeight = renderedWidth / videoAspect
        offsetX = 0f
        offsetY = (viewHeight - renderedHeight) / 2f
    }
    val normX = ((touchX - offsetX) / renderedWidth).coerceIn(0f, 1f).toDouble()
    val normY = ((touchY - offsetY) / renderedHeight).coerceIn(0f, 1f).toDouble()
    return Pair(normX, normY)
}

@Composable
fun RemoteDesktopScreen(
    status: String,
    statistics: StreamStatistics,
    isControlAuthorized: Boolean,
    renderer: RemoteVideoRenderer,
    repository: ConnectionRepository,
    onDisconnect: () -> Unit,
    onToggleOrientation: () -> Unit,
) {
    var mode by remember { mutableStateOf(ControlMode.DIRECT_TOUCH) }
    var selectedMonitor by remember { mutableStateOf(0) }
    var showKeyboard by remember { mutableStateOf(false) }
    var isToolbarExpanded by remember { mutableStateOf(false) }
    var showStatsOverlay by remember { mutableStateOf(false) }
    var isFitMode by remember { mutableStateOf(true) }
    var imeText by remember { mutableStateOf("") }
    val focusRequester = remember { FocusRequester() }
    val keyboardController = LocalSoftwareKeyboardController.current

    var viewWidth by remember { mutableStateOf(1) }
    var viewHeight by remember { mutableStateOf(1) }

    LaunchedEffect(showKeyboard) {
        if (showKeyboard) {
            focusRequester.requestFocus()
            keyboardController?.show()
        } else {
            keyboardController?.hide()
        }
    }

    LaunchedEffect(isFitMode) {
        renderer.setScalingType(
            if (isFitMode) org.webrtc.RendererCommon.ScalingType.SCALE_ASPECT_FIT
            else org.webrtc.RendererCommon.ScalingType.SCALE_ASPECT_FILL
        )
    }

    val currentMode by rememberUpdatedState(mode)
    val currentStats by rememberUpdatedState(statistics)
    val currentMonitor by rememberUpdatedState(selectedMonitor)
    val currentAuthorized by rememberUpdatedState(isControlAuthorized)
    val currentViewWidth by rememberUpdatedState(viewWidth)
    val currentViewHeight by rememberUpdatedState(viewHeight)

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(Color.Black)
            .onSizeChanged {
                viewWidth = it.width
                viewHeight = it.height
            }
            .pointerInput(Unit) {
                awaitPointerEventScope {
                    var lastTapTime = 0L
                    var lastTapPos = Offset.Zero

                    while (true) {
                        val downEvent = awaitPointerEvent(PointerEventPass.Main)
                        val downPointers = downEvent.changes.filter { it.pressed }
                        if (downPointers.isEmpty()) continue
                        if (!currentAuthorized) continue

                        val downTime = System.currentTimeMillis()
                        val initialCount = downPointers.size

                        if (initialCount >= 2) {
                            var moved = false
                            var p0Prev = downPointers[0].position
                            var p1Prev = downPointers[1].position
                            while (true) {
                                val ev = awaitPointerEvent(PointerEventPass.Main)
                                val currentPressed = ev.changes.filter { it.pressed }
                                if (currentPressed.size < 2) {
                                    val duration = System.currentTimeMillis() - downTime
                                    if (!moved && duration < 350) {
                                        if (currentMode == ControlMode.TOUCHPAD) {
                                            repository.sendMouseButton(InputProtocol.BUTTON_RIGHT, InputProtocol.ACTION_CLICK, 0.0, 0.0, currentMonitor)
                                        } else {
                                            val (nx, ny) = mapToNormalized(p0Prev.x, p0Prev.y, currentViewWidth, currentViewHeight, currentStats.width, currentStats.height)
                                            repository.sendMouseButton(InputProtocol.BUTTON_RIGHT, InputProtocol.ACTION_CLICK, nx, ny, currentMonitor)
                                        }
                                    }
                                    break
                                }
                                val p0 = currentPressed[0]
                                val p1 = currentPressed[1]
                                val dx = ((p0.position.x - p0Prev.x) + (p1.position.x - p1Prev.x)) / 2f
                                val dy = ((p0.position.y - p0Prev.y) + (p1.position.y - p1Prev.y)) / 2f
                                p0Prev = p0.position
                                p1Prev = p1.position
                                if (hypot(dx, dy) > 2f) {
                                    moved = true
                                    val (nx, ny) = mapToNormalized(p0.position.x, p0.position.y, currentViewWidth, currentViewHeight, currentStats.width, currentStats.height)
                                    repository.sendMouseScroll(dx.toDouble() * 2.0, -dy.toDouble() * 2.0, nx, ny, currentMonitor)
                                }
                                ev.changes.forEach { it.consume() }
                            }
                        } else {
                            val downP = downPointers[0]
                            val downPos = downP.position
                            var prevPos = downPos
                            var hasMovedSignificantly = false
                            var isDragStarted = false
                            var isLongPressed = false

                            while (true) {
                                val ev = awaitPointerEvent(PointerEventPass.Main)
                                val currentPressed = ev.changes.filter { it.pressed }
                                val now = System.currentTimeMillis()

                                if (currentPressed.isEmpty()) {
                                    val duration = now - downTime
                                    if (isDragStarted) {
                                        if (currentMode == ControlMode.DIRECT_TOUCH) {
                                            val (nx, ny) = mapToNormalized(prevPos.x, prevPos.y, currentViewWidth, currentViewHeight, currentStats.width, currentStats.height)
                                            repository.sendMouseButton(InputProtocol.BUTTON_LEFT, InputProtocol.ACTION_UP, nx, ny, currentMonitor)
                                        } else {
                                            repository.sendMouseButton(InputProtocol.BUTTON_LEFT, InputProtocol.ACTION_UP, 0.0, 0.0, currentMonitor)
                                        }
                                    } else if (!hasMovedSignificantly) {
                                        if (duration >= 500) {
                                            if (currentMode == ControlMode.DIRECT_TOUCH) {
                                                val (nx, ny) = mapToNormalized(downPos.x, downPos.y, currentViewWidth, currentViewHeight, currentStats.width, currentStats.height)
                                                repository.sendMouseButton(InputProtocol.BUTTON_RIGHT, InputProtocol.ACTION_CLICK, nx, ny, currentMonitor)
                                            } else {
                                                repository.sendMouseButton(InputProtocol.BUTTON_RIGHT, InputProtocol.ACTION_CLICK, 0.0, 0.0, currentMonitor)
                                            }
                                        } else {
                                            val (nx, ny) = mapToNormalized(downPos.x, downPos.y, currentViewWidth, currentViewHeight, currentStats.width, currentStats.height)
                                            if (now - lastTapTime < 350 && hypot(downPos.x - lastTapPos.x, downPos.y - lastTapPos.y) < 40f) {
                                                if (currentMode == ControlMode.DIRECT_TOUCH) {
                                                    repository.sendMouseButton(InputProtocol.BUTTON_LEFT, InputProtocol.ACTION_DOUBLE_CLICK, nx, ny, currentMonitor)
                                                } else {
                                                    repository.sendMouseButton(InputProtocol.BUTTON_LEFT, InputProtocol.ACTION_DOUBLE_CLICK, 0.0, 0.0, currentMonitor)
                                                }
                                                lastTapTime = 0L
                                            } else {
                                                if (currentMode == ControlMode.DIRECT_TOUCH) {
                                                    repository.sendMouseButton(InputProtocol.BUTTON_LEFT, InputProtocol.ACTION_CLICK, nx, ny, currentMonitor)
                                                } else {
                                                    repository.sendMouseButton(InputProtocol.BUTTON_LEFT, InputProtocol.ACTION_CLICK, 0.0, 0.0, currentMonitor)
                                                }
                                                lastTapTime = now
                                                lastTapPos = downPos
                                            }
                                        }
                                    }
                                    break
                                }

                                if (currentPressed.size > 1) {
                                    break
                                }

                                val p = currentPressed[0]
                                val currentPos = p.position
                                val deltaFromDown = currentPos - downPos
                                val delta = currentPos - prevPos
                                prevPos = currentPos

                                if (hypot(deltaFromDown.x, deltaFromDown.y) > 12f) {
                                    hasMovedSignificantly = true
                                }

                                if (currentMode == ControlMode.DIRECT_TOUCH) {
                                    val (nx, ny) = mapToNormalized(currentPos.x, currentPos.y, currentViewWidth, currentViewHeight, currentStats.width, currentStats.height)
                                    if (hasMovedSignificantly) {
                                        if (!isDragStarted) {
                                            isDragStarted = true
                                            repository.sendMouseButton(InputProtocol.BUTTON_LEFT, InputProtocol.ACTION_DOWN, nx, ny, currentMonitor)
                                        }
                                        repository.sendMouseMove(nx, ny, monitorIndex = currentMonitor, isRelative = false)
                                        p.consume()
                                    }
                                } else {
                                    if (!hasMovedSignificantly && (now - downTime) >= 500 && !isLongPressed) {
                                        isLongPressed = true
                                        isDragStarted = true
                                        repository.sendMouseButton(InputProtocol.BUTTON_LEFT, InputProtocol.ACTION_DOWN, 0.0, 0.0, currentMonitor)
                                    }
                                    if (hasMovedSignificantly) {
                                        val dx = delta.x.toDouble() * 1.6
                                        val dy = delta.y.toDouble() * 1.6
                                        repository.sendMouseMove(0.0, 0.0, dx, dy, monitorIndex = currentMonitor, isRelative = true)
                                        p.consume()
                                    }
                                }
                            }
                        }
                    }
                }
            }
    ) {
        val videoAspect = if (statistics.width > 0 && statistics.height > 0) {
            statistics.width.toFloat() / statistics.height.toFloat()
        } else {
            16f / 9f
        }
        val viewAspect = if (viewHeight > 0) viewWidth.toFloat() / viewHeight.toFloat() else videoAspect
        val matchHeight = viewAspect > videoAspect

        Box(
            modifier = Modifier.fillMaxSize(),
            contentAlignment = Alignment.Center
        ) {
            AndroidView(
                factory = {
                    renderer.detachFromParent()
                    renderer.setScalingType(
                        if (isFitMode) org.webrtc.RendererCommon.ScalingType.SCALE_ASPECT_FIT
                        else org.webrtc.RendererCommon.ScalingType.SCALE_ASPECT_FILL
                    )
                    renderer.view
                },
                modifier = if (isFitMode) {
                    Modifier
                        .fillMaxSize()
                        .aspectRatio(videoAspect, matchHeightConstraintsFirst = matchHeight)
                } else {
                    Modifier.fillMaxSize()
                }
            )
        }

        BasicTextField(
            value = imeText,
            onValueChange = { newText ->
                if (newText.length > imeText.length) {
                    val inserted = newText.substring(imeText.length)
                    repository.sendText(inserted)
                } else if (newText.length < imeText.length) {
                    val count = imeText.length - newText.length
                    repeat(count) {
                        repository.sendKey(InputProtocol.VK_BACK, InputProtocol.ACTION_CLICK)
                    }
                }
                imeText = if (newText.length > 50) newText.takeLast(10) else newText
            },
            keyboardOptions = KeyboardOptions(imeAction = ImeAction.Send),
            keyboardActions = KeyboardActions(
                onSend = {
                    repository.sendKey(InputProtocol.VK_RETURN, InputProtocol.ACTION_CLICK)
                }
            ),
            modifier = Modifier
                .focusRequester(focusRequester)
                .size(1.dp)
                .alpha(0.01f)
        )

        // Floating Toolbar & Diagnostics
        Column(
            modifier = Modifier
                .align(Alignment.TopCenter)
                .padding(top = 16.dp, start = 8.dp, end = 8.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            Surface(
                shape = RoundedCornerShape(20.dp),
                color = Color(0xDD202020),
                contentColor = Color.White,
                shadowElevation = 8.dp,
            ) {
                if (isToolbarExpanded) {
                    Column(Modifier.padding(horizontal = 8.dp, vertical = 4.dp)) {
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.spacedBy(6.dp),
                        ) {
                            Button(
                                onClick = {
                                    mode = if (mode == ControlMode.DIRECT_TOUCH) ControlMode.TOUCHPAD else ControlMode.DIRECT_TOUCH
                                },
                                colors = ButtonDefaults.buttonColors(
                                    containerColor = if (mode == ControlMode.DIRECT_TOUCH) Color(0xFF007ACC) else Color(0xFF6A1B9A)
                                ),
                                shape = RoundedCornerShape(12.dp),
                            ) {
                                Text(if (mode == ControlMode.DIRECT_TOUCH) "Direct Touch" else "Touchpad", fontSize = 12.sp)
                            }

                            if (isControlAuthorized) {
                                Surface(
                                    shape = RoundedCornerShape(12.dp),
                                    color = Color(0xFF1B5E20),
                                    modifier = Modifier.clickable { repository.releaseControl() }
                                ) {
                                    Text("Control: ON", color = Color(0xFF81C784), fontWeight = FontWeight.Bold, fontSize = 11.sp, modifier = Modifier.padding(horizontal = 8.dp, vertical = 6.dp))
                                }
                            } else {
                                Button(
                                    onClick = { repository.requestControl() },
                                    colors = ButtonDefaults.buttonColors(containerColor = Color(0xFFE65100)),
                                    shape = RoundedCornerShape(12.dp),
                                ) {
                                    Text("Request Control", fontSize = 11.sp)
                                }
                            }

                            Button(
                                onClick = { isFitMode = !isFitMode },
                                colors = ButtonDefaults.buttonColors(
                                    containerColor = if (isFitMode) Color(0xFF00796B) else Color(0xFFC2185B)
                                ),
                                shape = RoundedCornerShape(12.dp),
                            ) {
                                Text(if (isFitMode) "Fit (All Edges)" else "Fill (Zoomed)", fontSize = 11.sp)
                            }

                            OutlinedButton(
                                onClick = onToggleOrientation,
                                shape = RoundedCornerShape(12.dp),
                            ) {
                                Text("🔄 Rotate", fontSize = 11.sp)
                            }

                            OutlinedButton(
                                onClick = { showKeyboard = !showKeyboard },
                                shape = RoundedCornerShape(12.dp),
                            ) {
                                Text(if (showKeyboard) "Hide KB" else "KB", fontSize = 12.sp)
                            }

                            OutlinedButton(
                                onClick = { showStatsOverlay = !showStatsOverlay },
                                shape = RoundedCornerShape(12.dp),
                            ) {
                                Text(if (showStatsOverlay) "Hide Stats" else "Stats", fontSize = 12.sp)
                            }

                            OutlinedButton(
                                onClick = { selectedMonitor = (selectedMonitor + 1) % 2 },
                                shape = RoundedCornerShape(12.dp),
                            ) {
                                Text("M:$selectedMonitor", fontSize = 12.sp)
                            }

                            Button(
                                onClick = onDisconnect,
                                colors = ButtonDefaults.buttonColors(containerColor = Color(0xFFB71C1C)),
                                shape = RoundedCornerShape(12.dp),
                            ) {
                                Text("✕", fontSize = 12.sp)
                            }

                            Box(
                                modifier = Modifier
                                    .size(28.dp)
                                    .clip(CircleShape)
                                    .background(Color(0xFF333333))
                                    .clickable { isToolbarExpanded = false },
                                contentAlignment = Alignment.Center
                            ) {
                                Text("▲", fontSize = 10.sp, color = Color.White)
                            }
                        }

                        if (showKeyboard) {
                            Spacer(Modifier.height(4.dp))
                            Row(
                                modifier = Modifier.horizontalScroll(rememberScrollState()),
                                horizontalArrangement = Arrangement.spacedBy(4.dp)
                            ) {
                                QuickKey("Esc") { repository.sendKey(InputProtocol.VK_ESCAPE, InputProtocol.ACTION_CLICK) }
                                QuickKey("Tab") { repository.sendKey(InputProtocol.VK_TAB, InputProtocol.ACTION_CLICK) }
                                QuickKey("Enter") { repository.sendKey(InputProtocol.VK_RETURN, InputProtocol.ACTION_CLICK) }
                                QuickKey("⌫") { repository.sendKey(InputProtocol.VK_BACK, InputProtocol.ACTION_CLICK) }
                                QuickKey("Win") { repository.sendKey(InputProtocol.VK_LWIN, InputProtocol.ACTION_CLICK) }
                                QuickKey("Del") { repository.sendKey(InputProtocol.VK_DELETE, InputProtocol.ACTION_CLICK) }
                                QuickKey("Ctrl+C") {
                                    repository.sendKey(InputProtocol.VK_CONTROL, InputProtocol.ACTION_DOWN)
                                    repository.sendKey('C'.code, InputProtocol.ACTION_CLICK, modifiers = InputProtocol.MOD_CONTROL)
                                    repository.sendKey(InputProtocol.VK_CONTROL, InputProtocol.ACTION_UP)
                                }
                                QuickKey("Ctrl+V") {
                                    repository.sendKey(InputProtocol.VK_CONTROL, InputProtocol.ACTION_DOWN)
                                    repository.sendKey('V'.code, InputProtocol.ACTION_CLICK, modifiers = InputProtocol.MOD_CONTROL)
                                    repository.sendKey(InputProtocol.VK_CONTROL, InputProtocol.ACTION_UP)
                                }
                                QuickKey("↑") { repository.sendKey(InputProtocol.VK_UP, InputProtocol.ACTION_CLICK) }
                                QuickKey("↓") { repository.sendKey(InputProtocol.VK_DOWN, InputProtocol.ACTION_CLICK) }
                                QuickKey("←") { repository.sendKey(InputProtocol.VK_LEFT, InputProtocol.ACTION_CLICK) }
                                QuickKey("→") { repository.sendKey(InputProtocol.VK_RIGHT, InputProtocol.ACTION_CLICK) }
                            }
                        }
                    }
                } else {
                    Row(
                        modifier = Modifier
                            .clickable { isToolbarExpanded = true }
                            .padding(horizontal = 12.dp, vertical = 6.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                    ) {
                        Text(if (mode == ControlMode.DIRECT_TOUCH) "Touch" else "Touchpad", fontSize = 11.sp)
                        Text(if (isFitMode) "Fit (All Edges)" else "Fill", fontSize = 11.sp, color = Color(0xFF80DEEA))
                        Text("•", color = if (isControlAuthorized) Color.Green else Color.Yellow, fontSize = 14.sp)
                        Text("⚙️ Tools", fontSize = 10.sp, color = Color(0xFFBBBBBB))
                    }
                }
            }

            if (showStatsOverlay) {
                Spacer(Modifier.height(8.dp))
                Surface(
                    shape = RoundedCornerShape(12.dp),
                    color = Color(0xEE1A1A1A),
                    contentColor = Color.White,
                    shadowElevation = 6.dp,
                    modifier = Modifier.fillMaxWidth(0.9f)
                ) {
                    Column(Modifier.padding(10.dp), verticalArrangement = Arrangement.spacedBy(3.dp)) {
                        Text("Diagnostics & Live Metrics", fontWeight = FontWeight.Bold, fontSize = 12.sp, color = Color(0xFF64B5F6))
                        val res = if (statistics.width > 0 && statistics.height > 0) "${statistics.width} × ${statistics.height}" else "Detecting..."
                        val rtt = statistics.roundTripMs?.let { "%.1f ms".format(it) } ?: "—"
                        Text("Status: ${statistics.state} (ICE: ${statistics.iceConnectionState} • ${statistics.iceCandidateType})", fontSize = 11.sp)
                        Text("Resolution: $res | Decoded FPS: %.1f | Rendered FPS: %.1f".format(statistics.decodedFps, statistics.renderedFps), fontSize = 11.sp)
                        Text("RTT: $rtt | Packets lost: ${statistics.packetsLost} | Drops: ${statistics.rendererDropCount}", fontSize = 11.sp)
                        Text("Decoder: ${statistics.decoderName ?: "Default"} | Track: ${if (statistics.videoTrackEnabled) "Active" else "Inactive"}", fontSize = 11.sp)
                        Text("Frames: Rx=${statistics.framesReceived} Dec=${statistics.framesDecoded} Rend=${statistics.framesRendered} | Surface: ${statistics.surfaceState}", fontSize = 10.sp, color = Color(0xFFAAAAAA))
                    }
                }
            }
        }

        // Connection interrupted notification banner
        if (status.contains("interrupted", ignoreCase = true) || status == "Connecting") {
            Surface(
                shape = RoundedCornerShape(12.dp),
                color = Color(0xDDCC3300),
                modifier = Modifier
                    .align(Alignment.BottomCenter)
                    .padding(bottom = 32.dp)
            ) {
                Text(
                    text = "⚠️ Connection interrupted — Reconnecting...",
                    color = Color.White,
                    fontWeight = FontWeight.Bold,
                    fontSize = 12.sp,
                    modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp)
                )
            }
        }
    }
}

@Composable
private fun QuickKey(label: String, onClick: () -> Unit) {
    Surface(
        shape = RoundedCornerShape(8.dp),
        color = Color(0xFF37474F),
        modifier = Modifier.clickable(onClick = onClick)
    ) {
        Text(
            text = label,
            fontSize = 11.sp,
            fontWeight = FontWeight.Medium,
            color = Color.White,
            modifier = Modifier.padding(horizontal = 8.dp, vertical = 4.dp)
        )
    }
}

@Composable
private fun ConnectionScreen(
    status: String,
    statistics: StreamStatistics,
    isControlAuthorized: Boolean,
    onConnectPin: (String, String, String, Boolean) -> Unit,
    onConnectToken: (String, String, String, () -> Unit) -> Unit,
    getSavedToken: (String) -> String?,
    clearSavedToken: (String) -> Unit,
    onDisconnect: () -> Unit,
    onEnterFullScreen: () -> Unit,
) {
    var isInternetMode by remember { mutableStateOf(false) }
    var userId by remember { mutableStateOf("") }
    var passwordPin by remember { mutableStateOf("") }
    var rememberHost by remember { mutableStateOf(true) }
    val context = androidx.compose.ui.platform.LocalContext.current
    val prefs = remember { context.getSharedPreferences("windroid_settings", Context.MODE_PRIVATE) }
    var localSignalingUrl by remember {
        mutableStateOf(prefs.getString("local_url", "https://192.168.31.167:8765") ?: "https://192.168.31.167:8765")
    }
    var publicSignalingUrl by remember {
        mutableStateOf(prefs.getString("public_url", "auto") ?: "auto")
    }
    var updateSource by remember {
        mutableStateOf(prefs.getString("update_source", "") ?: "")
    }
    var availableUpdate by remember { mutableStateOf<UpdateInfo?>(null) }
    var updateStatusMessage by remember { mutableStateOf<String?>(null) }
    var showAdvanced by remember { mutableStateOf(false) }

    LaunchedEffect(Unit) {
        val savedSource = updateSource.trim()
        if (savedSource.isNotEmpty()) {
            val currentVer = UpdateChecker.currentAppVersion(context)
            UpdateChecker.checkForUpdates(savedSource, currentVer) { result ->
                if (result is UpdateCheckResult.Available) {
                    availableUpdate = result.info
                }
            }
        }
    }

    val activeUrl = if (isInternetMode) {
        if (publicSignalingUrl.contains("*") || publicSignalingUrl.isBlank()) "auto" else publicSignalingUrl.trim()
    } else {
        if (localSignalingUrl.isBlank()) "https://192.168.31.167:8765" else localSignalingUrl.trim()
    }
    val savedToken = if (userId.length >= 3) getSavedToken(userId) else null

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(20.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp),
    ) {
        Spacer(Modifier.height(8.dp))
        Text(
            "WinDroid Remote",
            style = MaterialTheme.typography.headlineMedium,
            fontWeight = FontWeight.Bold,
            color = MaterialTheme.colorScheme.primary,
        )

        // Connection Mode Selector
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            Button(
                onClick = { isInternetMode = false },
                modifier = Modifier.weight(1f),
                colors = ButtonDefaults.buttonColors(
                    containerColor = if (!isInternetMode) Color(0xFF1565C0) else Color(0xFF37474F),
                ),
                shape = RoundedCornerShape(12.dp),
            ) {
                Text(
                    "🏠 Local Wi-Fi",
                    fontWeight = if (!isInternetMode) FontWeight.Bold else FontWeight.Normal,
                    fontSize = 13.sp,
                )
            }
            Button(
                onClick = { isInternetMode = true },
                modifier = Modifier.weight(1f),
                colors = ButtonDefaults.buttonColors(
                    containerColor = if (isInternetMode) Color(0xFF2E7D32) else Color(0xFF37474F),
                ),
                shape = RoundedCornerShape(12.dp),
            ) {
                Text(
                    "🌐 Internet (4G/5G)",
                    fontWeight = if (isInternetMode) FontWeight.Bold else FontWeight.Normal,
                    fontSize = 13.sp,
                )
            }
        }

        Text(
            if (isInternetMode) {
                "Connect anywhere over 4G/5G or remote Wi-Fi without port forwarding using public signaling & STUN/TURN relays."
            } else {
                "Connect your phone and PC when both are on the same home or office Wi-Fi network."
            },
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )

        Card(
            modifier = Modifier.fillMaxWidth(),
            colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceVariant.copy(alpha = 0.5f)),
            shape = RoundedCornerShape(16.dp),
        ) {
            Column(
                modifier = Modifier.padding(16.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                OutlinedTextField(
                    value = userId,
                    onValueChange = { if (it.length <= 6) userId = it.filter { char -> char.isDigit() } },
                    label = { Text("PC User ID (6 digits)") },
                    placeholder = { Text("e.g. 123456") },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth(),
                    keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number, imeAction = ImeAction.Next),
                    textStyle = MaterialTheme.typography.titleLarge.copy(fontWeight = FontWeight.Bold),
                    shape = RoundedCornerShape(12.dp),
                )

                if (savedToken != null) {
                    Surface(
                        shape = RoundedCornerShape(12.dp),
                        color = Color(0xFF1B5E20).copy(alpha = 0.2f),
                        border = androidx.compose.foundation.BorderStroke(1.dp, Color(0xFF4CAF50)),
                        modifier = Modifier.fillMaxWidth(),
                    ) {
                        Column(Modifier.padding(10.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                            Text(
                                "✓ Paired Host Recognized",
                                fontWeight = FontWeight.Bold,
                                color = Color(0xFF81C784),
                                fontSize = 13.sp,
                            )
                            Text(
                                "This PC has a saved persistent pairing token. You can connect instantly without entering PIN.",
                                style = MaterialTheme.typography.bodySmall,
                            )
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.spacedBy(8.dp),
                            ) {
                                Button(
                                    onClick = {
                                        onConnectToken(activeUrl, userId.trim(), savedToken) {
                                            // Fallback if token rejected
                                        }
                                    },
                                    colors = ButtonDefaults.buttonColors(containerColor = Color(0xFF2E7D32)),
                                    modifier = Modifier.weight(1f),
                                    shape = RoundedCornerShape(8.dp),
                                ) {
                                    Text("⚡ Quick Reconnect", fontWeight = FontWeight.Bold)
                                }
                                OutlinedButton(
                                    onClick = { clearSavedToken(userId) },
                                    shape = RoundedCornerShape(8.dp),
                                ) {
                                    Text("Forget", color = Color(0xFFE57373))
                                }
                            }
                        }
                    }
                }

                OutlinedTextField(
                    value = passwordPin,
                    onValueChange = { if (it.length <= 6) passwordPin = it.filter { char -> char.isDigit() } },
                    label = { Text("PC Password / PIN (6 digits)") },
                    placeholder = { Text("e.g. 654321") },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth(),
                    keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number, imeAction = ImeAction.Done),
                    textStyle = MaterialTheme.typography.titleLarge.copy(fontWeight = FontWeight.Bold),
                    shape = RoundedCornerShape(12.dp),
                )

                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    modifier = Modifier
                        .clickable { rememberHost = !rememberHost }
                        .padding(vertical = 4.dp),
                ) {
                    Text(
                        if (rememberHost) "☑ Remember this PC securely" else "☐ Remember this PC securely",
                        color = if (rememberHost) Color(0xFF64B5F6) else Color.Gray,
                        fontSize = 13.sp,
                    )
                }

                Row(
                    modifier = Modifier
                        .clickable { showAdvanced = !showAdvanced }
                        .padding(vertical = 2.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(
                        if (showAdvanced) "▲ Hide Server Settings" else "⚙️ Server Settings (Auto-Configured)",
                        color = Color(0xFF90CAF9),
                        fontSize = 12.sp,
                    )
                }

                if (showAdvanced) {
                    OutlinedTextField(
                        value = if (isInternetMode) publicSignalingUrl else localSignalingUrl,
                        onValueChange = {
                            if (isInternetMode) {
                                publicSignalingUrl = it
                                prefs.edit().putString("public_url", it).apply()
                            } else {
                                localSignalingUrl = it
                                prefs.edit().putString("local_url", it).apply()
                            }
                        },
                        label = { Text(if (isInternetMode) "Public Signaling URL (Tunnel / HTTPS)" else "Local Signaling URL (Wi-Fi)") },
                        placeholder = { Text("Server URL") },
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth(),
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri, imeAction = ImeAction.Done),
                        shape = RoundedCornerShape(12.dp),
                    )
                }

                Spacer(Modifier.height(4.dp))

                Button(
                    onClick = { onConnectPin(activeUrl, userId.trim(), passwordPin.trim(), rememberHost) },
                    enabled = userId.length >= 3 && passwordPin.length >= 4,
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(52.dp),
                    colors = ButtonDefaults.buttonColors(containerColor = if (isInternetMode) Color(0xFF2E7D32) else Color(0xFF1565C0)),
                    shape = RoundedCornerShape(12.dp),
                ) {
                    Text(
                        if (isInternetMode) "Connect via Internet" else "Connect & Control PC",
                        fontSize = 16.sp,
                        fontWeight = FontWeight.Bold,
                        color = Color.White,
                    )
                }

                if (status != "Disconnected") {
                    TextButton(
                        onClick = onDisconnect,
                        modifier = Modifier.align(Alignment.CenterHorizontally),
                    ) {
                        Text("Cancel / Disconnect", color = Color(0xFFD32F2F))
                    }
                }
            }
        }

        // Connection Status Card
        Card(
            modifier = Modifier.fillMaxWidth(),
            shape = RoundedCornerShape(12.dp),
        ) {
            Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Text(
                    text = "Status: $status",
                    style = MaterialTheme.typography.titleSmall,
                    fontWeight = FontWeight.SemiBold,
                    color = if (status.contains("error", ignoreCase = true) || status.contains("failed", ignoreCase = true)) {
                        Color(0xFFD32F2F)
                    } else if (status.contains("video", ignoreCase = true) || status.contains("approved", ignoreCase = true)) {
                        Color(0xFF2E7D32)
                    } else {
                        MaterialTheme.colorScheme.onSurface
                    },
                )

                if (status.contains("video", ignoreCase = true) || statistics.decodedFps > 0) {
                    val resolution = if (statistics.width > 0 && statistics.height > 0) {
                        "${statistics.width} × ${statistics.height}"
                    } else "—"
                    Text("Stream: $resolution @ %.1f FPS".format(statistics.decodedFps), style = MaterialTheme.typography.bodySmall)
                    Text("Route: ${statistics.iceCandidateType} (ICE: ${statistics.iceConnectionState})", style = MaterialTheme.typography.bodySmall)
                    Text("Remote Control: " + (if (isControlAuthorized) "ACTIVE (Authorized)" else "View Only"), style = MaterialTheme.typography.bodySmall)
                    Spacer(Modifier.height(4.dp))
                    Button(
                        onClick = onEnterFullScreen,
                        colors = ButtonDefaults.buttonColors(containerColor = Color(0xFF2E7D32)),
                        modifier = Modifier.fillMaxWidth(),
                    ) {
                        Text("Resume Fullscreen Desktop")
                    }
                }
            }
        }

        // Advanced Settings & Updates Row
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            TextButton(onClick = { showAdvanced = !showAdvanced }) {
                Text(if (showAdvanced) "▲ Hide Server Settings" else "▼ Server Settings (Advanced)")
            }
            TextButton(onClick = {
                val src = updateSource.trim()
                if (src.isEmpty()) {
                    showAdvanced = true
                    updateStatusMessage = "Enter your GitHub repo (owner/repo or URL) or version.json URL in Server Settings first."
                } else {
                    prefs.edit().putString("update_source", src).apply()
                    val currentVer = UpdateChecker.currentAppVersion(context)
                    UpdateChecker.checkForUpdates(src, currentVer) { result ->
                        when (result) {
                            is UpdateCheckResult.Available -> availableUpdate = result.info
                            is UpdateCheckResult.UpToDate -> updateStatusMessage = "You're up to date (v${result.currentVersion})."
                            is UpdateCheckResult.Error -> updateStatusMessage = "Update check failed: ${result.message}"
                        }
                    }
                }
            }) {
                Text("🔄 Check Updates")
            }
        }

        if (showAdvanced) {
            Card(
                modifier = Modifier.fillMaxWidth(),
                shape = RoundedCornerShape(12.dp),
            ) {
                Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    OutlinedTextField(
                        value = localSignalingUrl,
                        onValueChange = { localSignalingUrl = it },
                        label = { Text("Local Signaling Server URL") },
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth(),
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri),
                    )
                    OutlinedTextField(
                        value = updateSource,
                        onValueChange = {
                            updateSource = it
                            prefs.edit().putString("update_source", it.trim()).apply()
                        },
                        label = { Text("GitHub Repo (owner/repo) or version.json URL") },
                        placeholder = { Text("e.g. myuser/WinDroid-Remote") },
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth(),
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri),
                    )
                    Text(
                        "Default: https://192.168.31.167:8765. Over internet, STUN/TURN relays handle NAT traversal automatically.",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.outline,
                    )
                }
            }
        }

        availableUpdate?.let { info ->
            val currentVer = UpdateChecker.currentAppVersion(context)
            AlertDialog(
                onDismissRequest = { availableUpdate = null },
                title = { Text("Update Available (v${info.version})") },
                text = {
                    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        Text("Installed: v$currentVer → New: v${info.version}", fontWeight = FontWeight.SemiBold)
                        if (info.notes.isNotBlank()) {
                            Text(info.notes, style = MaterialTheme.typography.bodySmall)
                        }
                    }
                },
                confirmButton = {
                    Button(onClick = {
                        availableUpdate = null
                        if (info.downloadUrl.isNotBlank()) {
                            runCatching {
                                context.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(info.downloadUrl)))
                            }
                        }
                    }) {
                        Text("Download Update")
                    }
                },
                dismissButton = {
                    TextButton(onClick = { availableUpdate = null }) {
                        Text("Later")
                    }
                },
            )
        }

        updateStatusMessage?.let { msg ->
            AlertDialog(
                onDismissRequest = { updateStatusMessage = null },
                title = { Text("App Update") },
                text = { Text(msg) },
                confirmButton = {
                    TextButton(onClick = { updateStatusMessage = null }) {
                        Text("OK")
                    }
                },
            )
        }
    }
}
