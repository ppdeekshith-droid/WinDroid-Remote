package com.windroid.remote

import okhttp3.Call
import okhttp3.Callback
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okio.ByteString
import org.json.JSONObject
import java.io.IOException
import java.net.URI
import java.security.MessageDigest
import java.security.SecureRandom
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

class SignalingClient(
    baseUrl: String,
    private val deviceId: String,
    private val secret: String,
    private val okHttp: OkHttpClient = OkHttpClient(),
) {
    interface Listener {
        fun onMessage(message: JSONObject)
        fun onClosed(reason: String)
        fun onFailure(error: String)
    }

    private val base = baseUrl.trimEnd('/')
    private var sessionSocket: WebSocket? = null

    fun listHosts(callback: (Result<List<String>>) -> Unit) {
        val url = "$base/v1/hosts"
        val path = URI(url).rawPath
        val request = Request.Builder()
            .url(url)
            .header("Authorization", authorization("GET", path, ""))
            .get()
            .build()
        okHttp.newCall(request).enqueue(object : Callback {
            override fun onFailure(call: Call, error: IOException) = callback(Result.failure(error))

            override fun onResponse(call: Call, response: Response) {
                response.use {
                    if (!it.isSuccessful) {
                        callback(Result.failure(IOException("Host discovery failed (${it.code})")))
                        return
                    }
                    try {
                        val hosts = JSONObject(it.body?.string().orEmpty()).getJSONArray("hosts")
                        callback(Result.success(List(hosts.length()) { index -> hosts.getString(index) }))
                    } catch (error: Exception) {
                        callback(Result.failure(error))
                    }
                }
            }
        })
    }

    fun requestSession(hostId: String, callback: (Result<String>) -> Unit) {
        val url = "$base/v1/sessions"
        val path = URI(url).rawPath
        val body = JSONObject()
            .put("host_id", hostId)
            .put("device_id", deviceId)
            .toString()
        val request = Request.Builder()
            .url(url)
            .header("Authorization", authorization("POST", path, body))
            .post(body.toRequestBody(JSON_MEDIA_TYPE))
            .build()
        okHttp.newCall(request).enqueue(object : Callback {
            override fun onFailure(call: Call, error: IOException) = callback(Result.failure(error))

            override fun onResponse(call: Call, response: Response) {
                response.use {
                    if (!it.isSuccessful) {
                        callback(Result.failure(IOException("Session request failed (${it.code}): ${it.body?.string().orEmpty()}")))
                        return
                    }
                    try {
                        callback(Result.success(JSONObject(it.body?.string().orEmpty()).getString("session_id")))
                    } catch (error: Exception) {
                        callback(Result.failure(error))
                    }
                }
            }
        })
    }

    data class IceServerSpec(
        val urls: List<String>,
        val username: String? = null,
        val credential: String? = null,
    )

    data class JoinResult(
        val sessionId: String,
        val authToken: String? = null,
        val iceServers: List<IceServerSpec> = emptyList(),
    )

    private fun parseIceServers(json: JSONObject): List<IceServerSpec> {
        val result = mutableListOf<IceServerSpec>()
        val array = json.optJSONArray("ice_servers") ?: return result
        for (i in 0 until array.length()) {
            val obj = array.optJSONObject(i) ?: continue
            val urlsArray = obj.optJSONArray("urls")
            val urls = mutableListOf<String>()
            if (urlsArray != null) {
                for (j in 0 until urlsArray.length()) {
                    val u = urlsArray.optString(j)
                    if (u.isNotBlank()) urls.add(u)
                }
            }
            val user = obj.optString("username", "").takeIf { it.isNotBlank() }
            val cred = obj.optString("credential", "").takeIf { it.isNotBlank() }
            if (urls.isNotEmpty()) {
                result.add(IceServerSpec(urls, user, cred))
            }
        }
        return result
    }

    fun joinWithPin(
        hostId: String,
        pin: String,
        deviceId: String = "mobile-viewer",
        deviceName: String = "Android Device",
        callback: (Result<JoinResult>) -> Unit,
    ) {
        val url = "$base/v1/join"
        val body = JSONObject()
            .put("host_id", hostId)
            .put("pin", pin)
            .put("device_id", deviceId)
            .put("device_name", deviceName)
            .toString()
        executeJoin(url, body, callback)
    }

    fun joinWithToken(
        hostId: String,
        authToken: String,
        deviceId: String = "mobile-viewer",
        deviceName: String = "Android Device",
        callback: (Result<JoinResult>) -> Unit,
    ) {
        val url = "$base/v1/join"
        val body = JSONObject()
            .put("host_id", hostId)
            .put("auth_token", authToken)
            .put("device_id", deviceId)
            .put("device_name", deviceName)
            .toString()
        executeJoin(url, body, callback)
    }

    private fun executeJoin(url: String, body: String, callback: (Result<JoinResult>) -> Unit) {
        val request = Request.Builder()
            .url(url)
            .post(body.toRequestBody(JSON_MEDIA_TYPE))
            .build()
        okHttp.newCall(request).enqueue(object : Callback {
            override fun onFailure(call: Call, error: IOException) = callback(Result.failure(error))

            override fun onResponse(call: Call, response: Response) {
                response.use {
                    if (!it.isSuccessful) {
                        val errorBody = it.body?.string().orEmpty()
                        val msg = try {
                            JSONObject(errorBody).optString("detail", "Error ${it.code}")
                        } catch (e: Exception) {
                            "Connection failed (${it.code})"
                        }
                        callback(Result.failure(IOException(msg)))
                        return
                    }
                    try {
                        val sessionJson = JSONObject(it.body?.string().orEmpty())
                        val sessionId = sessionJson.getString("session_id")
                        val token = sessionJson.optString("auth_token", "").takeIf { t -> t.isNotBlank() }
                        val ice = parseIceServers(sessionJson)
                        callback(Result.success(JoinResult(sessionId, token, ice)))
                    } catch (error: Exception) {
                        callback(Result.failure(error))
                    }
                }
            }
        })
    }

    @Synchronized
    fun connectViewer(sessionId: String, listener: Listener) {
        val httpBase = base.replaceFirst(Regex("^https"), "wss").replaceFirst(Regex("^http"), "ws")
        val url = "$httpBase/v1/sessions/$sessionId?role=viewer"
        val pathAndQuery = URI(url).rawPath + "?" + URI(url).rawQuery
        val requestBuilder = Request.Builder().url(url)
        if (secret.isNotBlank()) {
            requestBuilder.header("Authorization", authorization("GET", pathAndQuery, ""))
        }
        val request = requestBuilder.build()
        sessionSocket?.cancel()
        sessionSocket = okHttp.newWebSocket(request, object : WebSocketListener() {
            override fun onMessage(webSocket: WebSocket, text: String) {
                try {
                    listener.onMessage(JSONObject(text))
                } catch (error: Exception) {
                    listener.onFailure("Malformed signaling response: ${error.message}")
                    webSocket.cancel()
                }
            }

            override fun onMessage(webSocket: WebSocket, bytes: ByteString) {
                listener.onFailure("Unexpected binary signaling message")
                webSocket.cancel()
            }

            override fun onClosed(webSocket: WebSocket, code: Int, reason: String) {
                listener.onClosed(reason.ifBlank { "Signaling disconnected ($code)" })
            }

            override fun onFailure(webSocket: WebSocket, error: Throwable, response: Response?) {
                listener.onFailure(error.message ?: "Signaling connection failed")
            }
        })
    }

    @Synchronized
    fun send(message: JSONObject): Boolean = sessionSocket?.send(message.toString()) == true

    @Synchronized
    fun disconnect() {
        sessionSocket?.send(JSONObject().put("type", "disconnect").put("reason", "user_cancelled").toString())
        sessionSocket?.close(1000, "user_cancelled")
        sessionSocket = null
    }

    private fun authorization(method: String, path: String, body: String): String {
        require(deviceId.matches(DEVICE_ID_REGEX)) { "Invalid device identifier" }
        require(secret.toByteArray(Charsets.UTF_8).size >= 32) { "Shared secret must contain at least 32 UTF-8 bytes" }
        val timestamp = (System.currentTimeMillis() / 1000L).toString()
        val nonceBytes = ByteArray(24).also(secureRandom::nextBytes)
        val nonce = android.util.Base64.encodeToString(nonceBytes, android.util.Base64.URL_SAFE or android.util.Base64.NO_WRAP or android.util.Base64.NO_PADDING)
        val bodyHash = MessageDigest.getInstance("SHA-256")
            .digest(body.toByteArray(Charsets.UTF_8))
            .joinToString("") { "%02x".format(it) }
        val message = "$method\n$path\n$timestamp\n$nonce\n$bodyHash"
        val mac = Mac.getInstance("HmacSHA256")
        mac.init(SecretKeySpec(secret.toByteArray(Charsets.UTF_8), "HmacSHA256"))
        val signature = mac.doFinal(message.toByteArray(Charsets.UTF_8))
            .joinToString("") { "%02x".format(it) }
        return "WD-HMAC $deviceId:$timestamp:$nonce:$signature"
    }

    companion object {
        private val JSON_MEDIA_TYPE = "application/json; charset=utf-8".toMediaType()
        private val DEVICE_ID_REGEX = Regex("^[A-Za-z0-9_.-]{1,64}$")
        private val secureRandom = SecureRandom()
    }
}
