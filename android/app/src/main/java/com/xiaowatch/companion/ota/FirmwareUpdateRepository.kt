package com.xiaowatch.companion.ota

import android.content.Context
import com.xiaowatch.companion.protocol.WatchBoardSpec
import com.xiaowatch.companion.protocol.WatchHardware
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.net.HttpURLConnection
import java.net.URL

data class FirmwareAsset(
    val name: String,
    val url: String,
    val size: Long
)

data class GithubReleaseInfo(
    val tagName: String,
    val version: String,
    val title: String,
    val notes: String,
    val publishedAt: String,
    val otaZipUrl: String,
    val otaZipName: String,
    val otaZipSize: Long,
    val htmlUrl: String,
    val apkUrl: String = "",
    val apkName: String = "",
    val apkSize: Long = 0L,
    val apkVersion: String = version,
    val firmwareAssets: List<FirmwareAsset> = emptyList()
) {
    val hasOtaAsset: Boolean get() = otaZipUrl.isNotBlank() || firmwareAssets.isNotEmpty()
    val hasApkAsset: Boolean get() = apkUrl.isNotBlank()

    /**
     * Select the best firmware OTA asset for a given XIAO board.
     * Falls back to legacy `xiaowatch_ota.zip` only for `xiao_nrf52840` or unknown legacy targets.
     */
    fun selectFirmwareAsset(board: WatchBoardSpec): FirmwareAsset? {
        val pool = firmwareAssets.ifEmpty {
            if (otaZipUrl.isNotBlank()) listOf(FirmwareAsset(otaZipName, otaZipUrl, otaZipSize))
            else emptyList()
        }
        if (pool.isEmpty()) return null

        val specificTokens = board.assetTokens.filter { it != "xiaowatch_ota" }
        val tokenMatch = pool.firstOrNull { asset ->
            val lower = asset.name.lowercase()
            specificTokens.any { tok -> lower.contains(tok) } &&
                (lower.endsWith(".zip") || lower.endsWith(".bin"))
        }
        if (tokenMatch != null) return tokenMatch

        val allowLegacyFallback = board.id == WatchHardware.XIAO_NRF52840.id ||
            board.id == WatchHardware.UNKNOWN_XIAO.id
        if (allowLegacyFallback && otaZipUrl.isNotBlank()) {
            return FirmwareAsset(otaZipName, otaZipUrl, otaZipSize)
        }
        return null
    }
}

/**
 * Queries GitHub Releases for newer XiaoWatch firmware builds and Android companion APKs,
 * downloading the Nordic DFU .zip OTA package or signed .apk update to local cache.
 */
class FirmwareUpdateRepository(private val context: Context) {

    companion object {
        const val DEFAULT_REPO = "thefoeyouknow/XiaoWatch"
        private const val MIN_APK_BYTES = 100_000L
        private val APK_VERSION_REGEX = Regex("""(?:^|[-_])v?(\d+\.\d+\.\d+)(?:[-_+.]|$)""", RegexOption.IGNORE_CASE)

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

        fun extractApkVersion(apkName: String, fallbackVersion: String): String {
            val stem = apkName.removeSuffix(".apk").removeSuffix(".APK")
            val match = APK_VERSION_REGEX.find(stem)
            return match?.groupValues?.getOrNull(1)?.takeIf { it.isNotBlank() } ?: fallbackVersion
        }

        fun parseReleaseJson(root: JSONObject): GithubReleaseInfo {
            val tag = root.optString("tag_name", "")
            val cleanVer = tag.removePrefix("v").removePrefix("V").ifBlank { "0.0.0" }
            val assets = root.optJSONArray("assets")

            var bestZipUrl = ""
            var bestZipName = ""
            var bestZipSize = 0L

            var bestApkUrl = ""
            var bestApkName = ""
            var bestApkSize = 0L
            val fwAssets = mutableListOf<FirmwareAsset>()

            if (assets != null) {
                for (i in 0 until assets.length()) {
                    val a = assets.getJSONObject(i)
                    val name = a.optString("name", "")
                    val dlUrl = a.optString("browser_download_url", "")
                    val size = a.optLong("size", 0L)
                    if (name.endsWith(".zip", ignoreCase = true) ||
                        (name.endsWith(".bin", ignoreCase = true) && name.contains("ota", ignoreCase = true))
                    ) {
                        fwAssets += FirmwareAsset(name = name, url = dlUrl, size = size)
                    }
                    if (name.endsWith(".zip", ignoreCase = true)) {
                        val isOtaNamed = name.contains("ota", ignoreCase = true)
                        if (bestZipUrl.isEmpty() || (isOtaNamed && !bestZipName.contains("ota", ignoreCase = true))) {
                            bestZipUrl = dlUrl
                            bestZipName = name
                            bestZipSize = size
                        }
                    } else if (name.endsWith(".apk", ignoreCase = true)) {
                        val isPreferred = name.contains("companion", ignoreCase = true) ||
                            name.contains("xiaowatch", ignoreCase = true)
                        val curPreferred = bestApkName.contains("companion", ignoreCase = true) ||
                            bestApkName.contains("xiaowatch", ignoreCase = true)
                        if (bestApkUrl.isEmpty() || (isPreferred && !curPreferred)) {
                            bestApkUrl = dlUrl
                            bestApkName = name
                            bestApkSize = size
                        }
                    }
                }
            }

            return GithubReleaseInfo(
                tagName = tag,
                version = cleanVer,
                title = root.optString("name", tag).ifBlank { tag },
                notes = root.optString("body", "").trim(),
                publishedAt = root.optString("published_at", "").take(10),
                otaZipUrl = bestZipUrl,
                otaZipName = bestZipName,
                otaZipSize = bestZipSize,
                htmlUrl = root.optString("html_url", ""),
                apkUrl = bestApkUrl,
                apkName = bestApkName,
                apkSize = bestApkSize,
                apkVersion = if (bestApkName.isNotBlank()) extractApkVersion(bestApkName, cleanVer) else cleanVer,
                firmwareAssets = fwAssets
            )
        }
    }

    private fun fetchRecentReleasesJson(repo: String): JSONArray {
        val url = "https://api.github.com/repos/$repo/releases?per_page=10"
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
        return JSONArray(body)
    }

    suspend fun fetchLatestRelease(repo: String = DEFAULT_REPO): Result<GithubReleaseInfo> =
        withContext(Dispatchers.IO) {
            runCatching {
                val arr = fetchRecentReleasesJson(repo)
                var firstPublic: GithubReleaseInfo? = null
                for (i in 0 until arr.length()) {
                    val obj = arr.getJSONObject(i)
                    if (obj.optBoolean("draft", false) || obj.optBoolean("prerelease", false)) {
                        continue
                    }
                    val info = parseReleaseJson(obj)
                    if (firstPublic == null) firstPublic = info
                    if (info.hasOtaAsset) return@runCatching info
                }
                firstPublic ?: error("No published GitHub releases found")
            }
        }

    suspend fun fetchLatestAppRelease(repo: String = DEFAULT_REPO): Result<GithubReleaseInfo?> =
        withContext(Dispatchers.IO) {
            runCatching {
                val arr = fetchRecentReleasesJson(repo)
                for (i in 0 until arr.length()) {
                    val obj = arr.getJSONObject(i)
                    if (obj.optBoolean("draft", false) || obj.optBoolean("prerelease", false)) {
                        continue
                    }
                    val info = parseReleaseJson(obj)
                    if (info.hasApkAsset) return@runCatching info
                }
                null
            }
        }

    suspend fun downloadOtaZip(
        info: GithubReleaseInfo,
        onProgress: (Int) -> Unit,
        assetOverride: FirmwareAsset? = null
    ): Result<File> = withContext(Dispatchers.IO) {
        runCatching {
            val targetUrl = assetOverride?.url ?: info.otaZipUrl
            val targetSize = assetOverride?.size ?: info.otaZipSize
            require(targetUrl.isNotBlank()) {
                "Release ${info.tagName} does not include an OTA .zip asset yet."
            }
            val dir = File(context.cacheDir, "ota").apply { mkdirs() }
            val safeName = info.version.replace(Regex("[^A-Za-z0-9._-]"), "_")
            val dest = File(dir, "xiaowatch_$safeName.zip")
            downloadUrlToFile(targetUrl, targetSize, dest, onProgress)
            dest
        }
    }

    suspend fun downloadApk(
        info: GithubReleaseInfo,
        onProgress: (Int) -> Unit
    ): Result<File> = withContext(Dispatchers.IO) {
        runCatching {
            require(info.apkUrl.isNotBlank()) {
                "Release ${info.tagName} does not include an Android .apk asset yet."
            }
            val dir = File(context.cacheDir, "apk").apply {
                mkdirs()
                listFiles()?.forEach { it.delete() }
            }
            val safeVer = info.apkVersion.replace(Regex("[^A-Za-z0-9._-]"), "_")
            val tmpFile = File(dir, "xiaowatch_companion_$safeVer.apk.tmp")
            val finalFile = File(dir, "xiaowatch_companion_$safeVer.apk")

            try {
                downloadUrlToFile(info.apkUrl, info.apkSize, tmpFile, onProgress)
                val size = tmpFile.length()
                if (size < MIN_APK_BYTES) {
                    error("Downloaded APK is unexpectedly small ($size bytes)")
                }
                val header = ByteArray(2)
                val read = FileInputStream(tmpFile).use { it.read(header) }
                if (read < 2 || header[0] != 0x50.toByte() || header[1] != 0x4B.toByte()) {
                    error("Downloaded file is not a valid APK archive")
                }
                if (finalFile.exists()) finalFile.delete()
                if (!tmpFile.renameTo(finalFile)) {
                    error("Failed to finalize downloaded APK")
                }
                finalFile
            } catch (t: Throwable) {
                tmpFile.delete()
                throw t
            }
        }
    }

    private fun downloadUrlToFile(
        urlStr: String,
        expectedSize: Long,
        dest: File,
        onProgress: (Int) -> Unit
    ) {
        val conn = (URL(urlStr).openConnection() as HttpURLConnection).apply {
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
            val total = conn.contentLengthLong.takeIf { it > 0L } ?: expectedSize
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
        } finally {
            conn.disconnect()
        }
    }
}
