package com.xiaowatch.companion.ota

import android.content.Context
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.net.HttpURLConnection
import java.net.URL

data class GithubReleaseInfo(
    val tagName: String,
    val version: String,
    val title: String,
    val notes: String,
    val publishedAt: String,
    val otaZipUrl: String,
    val otaZipName: String,
    val otaZipSize: Long,
    val htmlUrl: String
) {
    val hasOtaAsset: Boolean get() = otaZipUrl.isNotBlank()
}

/**
 * Queries GitHub Releases for newer XiaoWatch firmware builds and downloads the Nordic DFU .zip
 * OTA package to local cache.
 */
class FirmwareUpdateRepository(private val context: Context) {

    companion object {
        const val DEFAULT_REPO = "thefoeyouknow/XiaoWatch"

        /**
         * Compare two semver-like strings (e.g. "v2.1.0" vs "2.0.0").
         * Returns > 0 if a > b, < 0 if a < b, 0 if equal.
         */
        fun compareSemver(a: String, b: String): Int {
            fun parse(v: String): List<Int> =
                v.trim()
                    .removePrefix("v")
                    .removePrefix("V")
                    .substringBefore("-")
                    .substringBefore("+")
                    .split(".")
                    .map { part -> part.filter { it.isDigit() }.toIntOrNull() ?: 0 }

            val pa = parse(a)
            val pb = parse(b)
            val len = maxOf(pa.size, pb.size)
            for (i in 0 until len) {
                val va = pa.getOrElse(i) { 0 }
                val vb = pb.getOrElse(i) { 0 }
                if (va != vb) return va.compareTo(vb)
            }
            return 0
        }
    }

    suspend fun fetchLatestRelease(repo: String = DEFAULT_REPO): Result<GithubReleaseInfo> =
        withContext(Dispatchers.IO) {
            runCatching {
                val url = "https://api.github.com/repos/$repo/releases/latest"
                val conn = (URL(url).openConnection() as HttpURLConnection).apply {
                    requestMethod = "GET"
                    connectTimeout = 10_000
                    readTimeout = 10_000
                    setRequestProperty("Accept", "application/vnd.github+json")
                    setRequestProperty("User-Agent", "XiaoWatchCompanion/1.0")
                }
                val body = try {
                    val code = conn.responseCode
                    if (code !in 200..299) {
                        error("GitHub returned HTTP $code")
                    }
                    conn.inputStream.bufferedReader().use { it.readText() }
                } finally {
                    conn.disconnect()
                }

                val root = JSONObject(body)
                val tag = root.optString("tag_name", "")
                val cleanVer = tag.removePrefix("v").removePrefix("V").ifBlank { "0.0.0" }
                val assets = root.optJSONArray("assets")

                var bestUrl = ""
                var bestName = ""
                var bestSize = 0L
                if (assets != null) {
                    for (i in 0 until assets.length()) {
                        val a = assets.getJSONObject(i)
                        val name = a.optString("name", "")
                        val dlUrl = a.optString("browser_download_url", "")
                        if (name.endsWith(".zip", ignoreCase = true)) {
                            val isOtaNamed = name.contains("ota", ignoreCase = true)
                            if (bestUrl.isEmpty() || isOtaNamed) {
                                bestUrl = dlUrl
                                bestName = name
                                bestSize = a.optLong("size", 0L)
                                if (isOtaNamed) break
                            }
                        }
                    }
                }

                GithubReleaseInfo(
                    tagName = tag,
                    version = cleanVer,
                    title = root.optString("name", tag).ifBlank { tag },
                    notes = root.optString("body", "").trim(),
                    publishedAt = root.optString("published_at", "").take(10),
                    otaZipUrl = bestUrl,
                    otaZipName = bestName,
                    otaZipSize = bestSize,
                    htmlUrl = root.optString("html_url", "")
                )
            }
        }

    suspend fun downloadOtaZip(
        info: GithubReleaseInfo,
        onProgress: (Int) -> Unit
    ): Result<File> = withContext(Dispatchers.IO) {
        runCatching {
            require(info.otaZipUrl.isNotBlank()) {
                "Release ${info.tagName} does not include an OTA .zip asset yet."
            }
            val dir = File(context.cacheDir, "ota").apply { mkdirs() }
            val safeName = info.version.replace(Regex("[^A-Za-z0-9._-]"), "_")
            val dest = File(dir, "xiaowatch_$safeName.zip")

            val conn = (URL(info.otaZipUrl).openConnection() as HttpURLConnection).apply {
                instanceFollowRedirects = true
                connectTimeout = 15_000
                readTimeout = 30_000
                setRequestProperty("User-Agent", "XiaoWatchCompanion/1.0")
            }
            try {
                val code = conn.responseCode
                if (code !in 200..299) {
                    error("Download failed (HTTP $code)")
                }
                val total = conn.contentLengthLong.takeIf { it > 0L } ?: info.otaZipSize
                var readTotal = 0L
                val buf = ByteArray(8192)
                var lastPct = -1
                conn.inputStream.use { input ->
                    FileOutputStream(dest).use { output ->
                        while (true) {
                            val n = input.read(buf)
                            if (n <= 0) break
                            output.write(buf, 0, n)
                            readTotal += n
                            if (total > 0L) {
                                val pct = ((readTotal * 100L) / total).toInt().coerceIn(0, 100)
                                if (pct != lastPct) {
                                    lastPct = pct
                                    onProgress(pct)
                                }
                            }
                        }
                    }
                }
                onProgress(100)
                dest
            } finally {
                conn.disconnect()
            }
        }
    }
}
