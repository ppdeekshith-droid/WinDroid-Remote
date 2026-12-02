package com.windroid.remote

import android.content.Context
import android.os.Handler
import android.os.Looper
import okhttp3.OkHttpClient
import okhttp3.Request
import org.json.JSONObject
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit

data class UpdateInfo(
    val version: String,
    val notes: String,
    val downloadUrl: String,
)

sealed class UpdateCheckResult {
    data class Available(val info: UpdateInfo) : UpdateCheckResult()
    data class UpToDate(val currentVersion: String) : UpdateCheckResult()
    data class Error(val message: String) : UpdateCheckResult()
}

object UpdateChecker {
    private val client = OkHttpClient.Builder()
        .connectTimeout(8, TimeUnit.SECONDS)
        .readTimeout(8, TimeUnit.SECONDS)
        .followRedirects(true)
        .build()
    private val executor = Executors.newSingleThreadExecutor()
    private val mainHandler = Handler(Looper.getMainLooper())
    private val fullUrlRegex = Regex("""^https?://github\.com/([A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+?)(?:\.git)?/?$""")
    private val slugRegex = Regex("""^([A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+)$""")

    fun currentAppVersion(context: Context): String {
        return try {
            @Suppress("DEPRECATION")
            context.packageManager.getPackageInfo(context.packageName, 0).versionName ?: "0.3.0"
        } catch (_: Exception) {
            "0.3.0"
        }
    }

    fun extractGitHubSlug(source: String): String? {
        val trimmed = source.trim()
        fullUrlRegex.matchEntire(trimmed)?.let { return it.groupValues[1] }
        slugRegex.matchEntire(trimmed)?.let { return it.groupValues[1] }
        return null
    }

    fun candidateUrls(source: String): List<String> {
        val trimmed = source.trim()
        if (trimmed.isEmpty()) return emptyList()
        val slug = extractGitHubSlug(trimmed)
        return if (slug != null) {
            listOf(
                "https://raw.githubusercontent.com/$slug/main/version.json",
                "https://raw.githubusercontent.com/$slug/master/version.json",
                "https://api.github.com/repos/$slug/releases/latest",
            )
        } else {
            listOf(trimmed)
        }
    }

    fun normalizeVersion(raw: String): String {
        var v = raw.trim()
        if (v.startsWith("v", ignoreCase = true)) v = v.substring(1)
        val plusIdx = v.indexOf('+')
        if (plusIdx >= 0) v = v.substring(0, plusIdx)
        val dashIdx = v.indexOf('-')
        if (dashIdx >= 0) v = v.substring(0, dashIdx)
        return v
    }

    fun isNewerVersion(remoteVersion: String, currentVersion: String): Boolean {
        val remoteParts = normalizeVersion(remoteVersion).split('.').mapNotNull { it.toIntOrNull() }
        val currentParts = normalizeVersion(currentVersion).split('.').mapNotNull { it.toIntOrNull() }
        if (remoteParts.isEmpty() || currentParts.isEmpty()) return false
        val maxLen = maxOf(remoteParts.size, currentParts.size)
        for (i in 0 until maxLen) {
            val r = remoteParts.getOrElse(i) { 0 }
            val c = currentParts.getOrElse(i) { 0 }
            if (r != c) return r > c
        }
        return false
    }

    fun checkForUpdates(
        source: String,
        currentVersion: String,
        onResult: (UpdateCheckResult) -> Unit,
    ) {
        val urls = candidateUrls(source)
        if (urls.isEmpty()) {
            mainHandler.post {
                onResult(UpdateCheckResult.Error("No GitHub repo or version.json URL configured."))
            }
            return
        }

        executor.execute {
            var lastError = "Could not fetch update manifest."
            for (url in urls) {
                try {
                    val req = Request.Builder()
                        .url(url)
                        .header("User-Agent", "WinDroidRemote-Android")
                        .header("Accept", "application/json")
                        .build()
                    client.newCall(req).execute().use { resp ->
                        if (!resp.isSuccessful) {
                            lastError = "HTTP ${resp.code} from $url"
                            return@use
                        }
                        val body = resp.body?.string().orEmpty()
                        val obj = JSONObject(body)
                        var remoteVer = obj.optString("version").trim()
                        var notes = obj.optString("notes").trim()
                        var downloadUrl = obj.optString("android_url").trim()

                        if (remoteVer.isEmpty() && obj.has("tag_name")) {
                            remoteVer = obj.optString("tag_name").trim()
                            notes = obj.optString("body").trim()
                            val assets = obj.optJSONArray("assets")
                            if (assets != null) {
                                for (i in 0 until assets.length()) {
                                    val asset = assets.optJSONObject(i) ?: continue
                                    if (asset.optString("name").endsWith(".apk", ignoreCase = true)) {
                                        downloadUrl = asset.optString("browser_download_url").trim()
                                        break
                                    }
                                }
                            }
                            if (downloadUrl.isEmpty()) {
                                downloadUrl = obj.optString("html_url").trim()
                            }
                        }

                        if (downloadUrl.isEmpty()) {
                            downloadUrl = obj.optString("repo_url").trim()
                        }
                        if (downloadUrl.isEmpty()) {
                            val slug = extractGitHubSlug(source)
                            downloadUrl = if (slug != null) {
                                "https://github.com/$slug/releases/latest"
                            } else {
                                source.trim()
                            }
                        }

                        if (remoteVer.isEmpty()) {
                            lastError = "Update manifest missing version field."
                            return@use
                        }

                        val result = if (isNewerVersion(remoteVer, currentVersion)) {
                            UpdateCheckResult.Available(
                                UpdateInfo(
                                    version = normalizeVersion(remoteVer),
                                    notes = notes,
                                    downloadUrl = downloadUrl,
                                )
                            )
                        } else {
                            UpdateCheckResult.UpToDate(currentVersion)
                        }
                        mainHandler.post { onResult(result) }
                        return@execute
                    }
                } catch (e: Exception) {
                    lastError = e.message ?: "Network error"
                }
            }
            mainHandler.post { onResult(UpdateCheckResult.Error(lastError)) }
        }
    }
}
