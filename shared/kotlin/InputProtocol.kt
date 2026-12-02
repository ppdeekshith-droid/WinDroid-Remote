package com.windroid.protocol

import org.json.JSONObject

object InputProtocol {
    const val VERSION = 1
    const val MAX_PAYLOAD_BYTES = 16384
    const val MAX_TEXT_LENGTH = 256
    const val MAX_CLOCK_SKEW_MS = 5000L

    // Event Types
    const val TYPE_MOUSE_MOVE = "mouse_move"
    const val TYPE_MOUSE_BUTTON = "mouse_button"
    const val TYPE_MOUSE_SCROLL = "mouse_scroll"
    const val TYPE_KEY = "key"
    const val TYPE_TEXT = "text"
    const val TYPE_CONTROL = "control"

    // Buttons
    const val BUTTON_LEFT = "left"
    const val BUTTON_RIGHT = "right"
    const val BUTTON_MIDDLE = "middle"

    // Mouse Actions
    const val ACTION_DOWN = "down"
    const val ACTION_UP = "up"
    const val ACTION_CLICK = "click"
    const val ACTION_DOUBLE_CLICK = "double_click"

    // Control Actions
    const val CONTROL_REQUEST = "request_control"
    const val CONTROL_RELEASE = "release_control"
    const val CONTROL_GRANTED = "control_granted"
    const val CONTROL_REVOKED = "control_revoked"
    const val CONTROL_HEARTBEAT = "heartbeat"

    // Common Windows Virtual-Key Codes
    const val VK_BACK = 0x08
    const val VK_TAB = 0x09
    const val VK_RETURN = 0x0D
    const val VK_SHIFT = 0x10
    const val VK_CONTROL = 0x11
    const val VK_MENU = 0x12 // Alt
    const val VK_PAUSE = 0x13
    const val VK_CAPITAL = 0x14 // Caps Lock
    const val VK_ESCAPE = 0x1B
    const val VK_SPACE = 0x20
    const val VK_PRIOR = 0x21 // Page Up
    const val VK_NEXT = 0x22 // Page Down
    const val VK_END = 0x23
    const val VK_HOME = 0x24
    const val VK_LEFT = 0x25
    const val VK_UP = 0x26
    const val VK_RIGHT = 0x27
    const val VK_DOWN = 0x28
    const val VK_INSERT = 0x2D
    const val VK_DELETE = 0x2E
    const val VK_LWIN = 0x5B // Windows key

    // Key Modifiers
    const val MOD_SHIFT = 1
    const val MOD_CONTROL = 2
    const val MOD_ALT = 4
    const val MOD_META = 8

    fun createMouseMove(
        sessionId: String,
        seq: Long,
        x: Double,
        y: Double,
        dx: Double = 0.0,
        dy: Double = 0.0,
        monitorIndex: Int = 0,
        isRelative: Boolean = false,
        timestampMs: Long = System.currentTimeMillis()
    ): JSONObject = JSONObject().apply {
        put("v", VERSION)
        put("sid", sessionId)
        put("seq", seq)
        put("ts", timestampMs)
        put("type", TYPE_MOUSE_MOVE)
        put("x", x)
        put("y", y)
        put("dx", dx)
        put("dy", dy)
        put("mon", monitorIndex)
        put("rel", isRelative)
    }

    fun createMouseButton(
        sessionId: String,
        seq: Long,
        button: String,
        action: String,
        x: Double,
        y: Double,
        monitorIndex: Int = 0,
        timestampMs: Long = System.currentTimeMillis()
    ): JSONObject = JSONObject().apply {
        put("v", VERSION)
        put("sid", sessionId)
        put("seq", seq)
        put("ts", timestampMs)
        put("type", TYPE_MOUSE_BUTTON)
        put("btn", button)
        put("act", action)
        put("x", x)
        put("y", y)
        put("mon", monitorIndex)
    }

    fun createMouseScroll(
        sessionId: String,
        seq: Long,
        dx: Double,
        dy: Double,
        x: Double = 0.0,
        y: Double = 0.0,
        monitorIndex: Int = 0,
        timestampMs: Long = System.currentTimeMillis()
    ): JSONObject = JSONObject().apply {
        put("v", VERSION)
        put("sid", sessionId)
        put("seq", seq)
        put("ts", timestampMs)
        put("type", TYPE_MOUSE_SCROLL)
        put("dx", dx)
        put("dy", dy)
        put("x", x)
        put("y", y)
        put("mon", monitorIndex)
    }

    fun createKey(
        sessionId: String,
        seq: Long,
        keyCode: Int,
        action: String,
        modifiers: Int = 0,
        timestampMs: Long = System.currentTimeMillis()
    ): JSONObject = JSONObject().apply {
        put("v", VERSION)
        put("sid", sessionId)
        put("seq", seq)
        put("ts", timestampMs)
        put("type", TYPE_KEY)
        put("code", keyCode)
        put("act", action)
        put("mod", modifiers)
    }

    fun createText(
        sessionId: String,
        seq: Long,
        text: String,
        timestampMs: Long = System.currentTimeMillis()
    ): JSONObject = JSONObject().apply {
        put("v", VERSION)
        put("sid", sessionId)
        put("seq", seq)
        put("ts", timestampMs)
        put("type", TYPE_TEXT)
        put("text", text.take(MAX_TEXT_LENGTH))
    }

    fun createControl(
        sessionId: String,
        seq: Long,
        action: String,
        timestampMs: Long = System.currentTimeMillis()
    ): JSONObject = JSONObject().apply {
        put("v", VERSION)
        put("sid", sessionId)
        put("seq", seq)
        put("ts", timestampMs)
        put("type", TYPE_CONTROL)
        put("act", action)
    }
}
