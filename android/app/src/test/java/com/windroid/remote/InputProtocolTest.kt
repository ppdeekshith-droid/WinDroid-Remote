package com.windroid.remote

import com.windroid.protocol.InputProtocol
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class InputProtocolTest {

    @Test
    fun testProtocolConstants() {
        assertEquals(1, InputProtocol.VERSION)
        assertEquals(16384, InputProtocol.MAX_PAYLOAD_BYTES)
        assertEquals(256, InputProtocol.MAX_TEXT_LENGTH)
        assertEquals(5000L, InputProtocol.MAX_CLOCK_SKEW_MS)
    }

    @Test
    fun testCreateMouseMove() {
        val json = InputProtocol.createMouseMove(
            sessionId = "sess-123",
            seq = 42L,
            x = 0.5,
            y = 0.75,
            dx = 5.0,
            dy = -3.0,
            monitorIndex = 1,
            isRelative = true,
            timestampMs = 1000000L
        )
        assertEquals(1, json.getInt("v"))
        assertEquals("sess-123", json.getString("sid"))
        assertEquals(42L, json.getLong("seq"))
        assertEquals(1000000L, json.getLong("ts"))
        assertEquals("mouse_move", json.getString("type"))
        assertEquals(0.5, json.getDouble("x"), 0.0001)
        assertEquals(0.75, json.getDouble("y"), 0.0001)
        assertEquals(5.0, json.getDouble("dx"), 0.0001)
        assertEquals(-3.0, json.getDouble("dy"), 0.0001)
        assertEquals(1, json.getInt("mon"))
        assertTrue(json.getBoolean("rel"))
    }

    @Test
    fun testCreateMouseButton() {
        val json = InputProtocol.createMouseButton(
            sessionId = "sess-123",
            seq = 10L,
            button = InputProtocol.BUTTON_LEFT,
            action = InputProtocol.ACTION_CLICK,
            x = 0.25,
            y = 0.35,
            monitorIndex = 0,
            timestampMs = 1000000L
        )
        assertEquals(1, json.getInt("v"))
        assertEquals("mouse_button", json.getString("type"))
        assertEquals("left", json.getString("btn"))
        assertEquals("click", json.getString("act"))
        assertEquals(0.25, json.getDouble("x"), 0.0001)
        assertEquals(0.35, json.getDouble("y"), 0.0001)
    }

    @Test
    fun testCreateMouseScroll() {
        val json = InputProtocol.createMouseScroll(
            sessionId = "sess-123",
            seq = 11L,
            dx = 1.0,
            dy = -2.5,
            x = 0.5,
            y = 0.5,
            monitorIndex = 0
        )
        assertEquals("mouse_scroll", json.getString("type"))
        assertEquals(1.0, json.getDouble("dx"), 0.0001)
        assertEquals(-2.5, json.getDouble("dy"), 0.0001)
    }

    @Test
    fun testCreateKey() {
        val json = InputProtocol.createKey(
            sessionId = "sess-123",
            seq = 12L,
            keyCode = InputProtocol.VK_RETURN,
            action = InputProtocol.ACTION_DOWN,
            modifiers = InputProtocol.MOD_CONTROL or InputProtocol.MOD_SHIFT
        )
        assertEquals("key", json.getString("type"))
        assertEquals(InputProtocol.VK_RETURN, json.getInt("code"))
        assertEquals("down", json.getString("act"))
        assertEquals(InputProtocol.MOD_CONTROL or InputProtocol.MOD_SHIFT, json.getInt("mod"))
    }

    @Test
    fun testCreateTextTruncation() {
        val longString = "A".repeat(300)
        val json = InputProtocol.createText(
            sessionId = "sess-123",
            seq = 13L,
            text = longString
        )
        assertEquals("text", json.getString("type"))
        assertEquals(InputProtocol.MAX_TEXT_LENGTH, json.getString("text").length)
    }

    @Test
    fun testCreateControl() {
        val json = InputProtocol.createControl(
            sessionId = "sess-123",
            seq = 14L,
            action = InputProtocol.CONTROL_REQUEST
        )
        assertEquals("control", json.getString("type"))
        assertEquals("request_control", json.getString("act"))
    }
}
