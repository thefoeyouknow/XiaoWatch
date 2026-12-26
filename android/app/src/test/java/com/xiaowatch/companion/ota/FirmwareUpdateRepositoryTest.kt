package com.xiaowatch.companion.ota

import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class FirmwareUpdateRepositoryTest {

    @Test
    fun compareSemver_handlesPrefixesAndMultiDigitParts() {
        assertTrue(FirmwareUpdateRepository.compareSemver("2.2.3", "1.0.0") > 0)
        assertEquals(0, FirmwareUpdateRepository.compareSemver("v2.2.3", "2.2.3"))
        assertTrue(FirmwareUpdateRepository.compareSemver("2.10.0", "2.2.9") > 0)
        assertTrue(FirmwareUpdateRepository.compareSemver("2.2.2", "2.2.3") < 0)
    }

    @Test
    fun extractApkVersion_prefersFilenameSemverAndFallsBack() {
        assertEquals(
            "2.2.4",
            FirmwareUpdateRepository.extractApkVersion("xiaowatch-companion-v2.2.4.apk", "2.2.3")
        )
        assertEquals(
            "2.3.0",
            FirmwareUpdateRepository.extractApkVersion("xiaowatch_companion_2.3.0.apk", "2.2.3")
        )
        assertEquals(
            "2.2.3",
            FirmwareUpdateRepository.extractApkVersion("xiaowatch-companion.apk", "2.2.3")
        )
    }

    @Test
    fun parseReleaseJson_parsesUnifiedReleaseWithApkAndOtaZip() {
        val json = JSONObject().apply {
            put("tag_name", "v2.2.3")
            put("name", "XiaoWatch v2.2.3")
            put("body", "Unified release")
            put("published_at", "2026-12-26T19:41:50Z")
            put("html_url", "https://github.com/thefoeyouknow/XiaoWatch/releases/tag/v2.2.3")
            put("assets", JSONArray().apply {
                put(JSONObject().apply {
                    put("name", "zephyr.uf2")
                    put("browser_download_url", "https://example.com/zephyr.uf2")
                    put("size", 1128960L)
                })
                put(JSONObject().apply {
                    put("name", "xiaowatch_ota.zip")
                    put("browser_download_url", "https://example.com/xiaowatch_ota.zip")
                    put("size", 363392L)
                })
                put(JSONObject().apply {
                    put("name", "xiaowatch-companion.apk")
                    put("browser_download_url", "https://example.com/xiaowatch-companion.apk")
                    put("size", 19555781L)
                })
            })
        }

        val info = FirmwareUpdateRepository.parseReleaseJson(json)
        assertEquals("v2.2.3", info.tagName)
        assertEquals("2.2.3", info.version)
        assertEquals("2026-12-26", info.publishedAt)
        assertTrue(info.hasOtaAsset)
        assertEquals("xiaowatch_ota.zip", info.otaZipName)
        assertEquals(363392L, info.otaZipSize)
        assertTrue(info.hasApkAsset)
        assertEquals("xiaowatch-companion.apk", info.apkName)
        assertEquals(19555781L, info.apkSize)
        assertEquals("2.2.3", info.apkVersion)
    }

    @Test
    fun parseReleaseJson_handlesFirmwareOnlyReleaseWithoutApk() {
        val json = JSONObject().apply {
            put("tag_name", "v2.2.2")
            put("name", "XiaoWatch v2.2.2")
            put("body", "Firmware only")
            put("published_at", "2026-12-25T21:44:54Z")
            put("html_url", "https://github.com/thefoeyouknow/XiaoWatch/releases/tag/v2.2.2")
            put("assets", JSONArray().apply {
                put(JSONObject().apply {
                    put("name", "xiaowatch_ota.zip")
                    put("browser_download_url", "https://example.com/xiaowatch_ota.zip")
                    put("size", 363700L)
                })
            })
        }

        val info = FirmwareUpdateRepository.parseReleaseJson(json)
        assertTrue(info.hasOtaAsset)
        assertFalse(info.hasApkAsset)
        assertEquals("", info.apkUrl)
        assertEquals("", info.apkName)
    }
}
