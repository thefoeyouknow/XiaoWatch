package com.xiaowatch.companion.protocol

import org.junit.Assert.assertEquals
import org.junit.Test

class WatchHardwareTest {

    @Test
    fun resolveBoard_handlesExplicitBoardDisAndLegacyFallback() {
        assertEquals(
            WatchHardware.XIAO_ESP32C6,
            WatchHardware.resolveBoard(boardId = "xiao_esp32c6", legacyHwId = "BANGLEJS", hasXwExtensions = true)
        )
        assertEquals(
            WatchHardware.XIAO_NRF54L15,
            WatchHardware.resolveBoard(disModel = "Seeed XIAO nRF54L15")
        )
        assertEquals(
            WatchHardware.XIAO_MG24,
            WatchHardware.resolveBoard(disHwRev = "XIAO-MG24-v1")
        )
        assertEquals(
            WatchHardware.XIAO_ESP32S31,
            WatchHardware.resolveBoard(boardId = "xiao_esp32s31")
        )
        assertEquals(
            WatchHardware.XIAO_ESP32S3,
            WatchHardware.resolveBoard(boardId = "xiao_esp32s3")
        )
        assertEquals(
            WatchHardware.XIAO_NRF52840,
            WatchHardware.resolveBoard(legacyHwId = "BANGLEJS", hasXwExtensions = true)
        )
        assertEquals(
            WatchHardware.UNKNOWN_XIAO,
            WatchHardware.resolveBoard()
        )
    }

    @Test
    fun resolveOtaTransport_prefersHintThenGattThenBoardDefault() {
        assertEquals(
            OtaTransportKind.MCUMGR_SMP,
            WatchHardware.resolveOtaTransport(otaHint = "smp", board = WatchHardware.XIAO_NRF52840)
        )
        assertEquals(
            OtaTransportKind.MCUMGR_SMP,
            WatchHardware.resolveOtaTransport(board = WatchHardware.XIAO_NRF52840, hasMcumgrSmp = true)
        )
        assertEquals(
            OtaTransportKind.NORDIC_DFU,
            WatchHardware.resolveOtaTransport(board = WatchHardware.XIAO_NRF52840, hasLegacyDfu = true)
        )
        assertEquals(
            OtaTransportKind.ESP_BLE_OTA,
            WatchHardware.resolveOtaTransport(board = WatchHardware.XIAO_ESP32C3)
        )
    }

    @Test
    fun parseLine_readsOptionalMultiBoardFieldsWithBackwardCompat() {
        val modern = WatchProtocol.parseLine(
            "{\"t\":\"xw_cfg\",\"ver\":\"3.0.0\",\"board\":\"xiao_esp32c6\",\"ota\":\"smp\",\"face\":0,\"accent\":0,\"night_red\":0,\"dual_tz\":0,\"bri\":75,\"to\":15,\"h12\":1,\"wrist\":1,\"alert\":0,\"goal\":10000,\"slot\":0,\"desk\":1} "
        ) as WatchEvent.WatchConfigEvent
        assertEquals("xiao_esp32c6", modern.config.boardId)
        assertEquals("smp", modern.config.otaTransport)

        val legacy = WatchProtocol.parseLine(
            "{\"t\":\"xw_cfg\",\"ver\":\"2.2.6\",\"face\":0,\"accent\":0,\"night_red\":0,\"dual_tz\":0,\"bri\":75,\"to\":15,\"h12\":1,\"wrist\":1,\"alert\":0,\"goal\":10000,\"slot\":0,\"desk\":1} "
        ) as WatchEvent.WatchConfigEvent
        assertEquals("", legacy.config.boardId)
        assertEquals("", legacy.config.otaTransport)
    }
}
