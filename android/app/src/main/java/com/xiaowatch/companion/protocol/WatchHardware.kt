package com.xiaowatch.companion.protocol

/**
 * Over-the-air firmware delivery transport supported by a XiaoWatch hardware target.
 */
enum class OtaTransportKind(val label: String) {
    NORDIC_DFU("Nordic BLE DFU"),
    MCUMGR_SMP("Zephyr MCUmgr SMP"),
    ESP_BLE_OTA("ESP BLE OTA"),
    UNKNOWN("Unknown OTA")
}

/**
 * Hardware target descriptor for any radio-equipped Seeed XIAO board running XiaoWatch.
 */
data class WatchBoardSpec(
    val id: String,
    val displayName: String,
    val shortName: String,
    val mcuFamily: String,
    val defaultOtaTransport: OtaTransportKind,
    val assetTokens: List<String>
)

/**
 * Registry and resolver for multi-XIAO board identity and OTA transport capabilities.
 *
 * Resolution order:
 * 1. Explicit `board` identifier from `xw_cfg` / `xw_diag` (future multi-board firmware)
 * 2. Standard BLE Device Information Service (0x180A) Model / Hardware Revision strings
 * 3. Legacy fallback to `xiao_nrf52840` when `xw_*` extensions or `BANGLEJS` are present
 */
object WatchHardware {
    val XIAO_NRF52840 = WatchBoardSpec(
        id = "xiao_nrf52840",
        displayName = "XIAO nRF52840 Sense",
        shortName = "nRF52840",
        mcuFamily = "nRF52",
        defaultOtaTransport = OtaTransportKind.NORDIC_DFU,
        assetTokens = listOf("nrf52840", "xiao_ble", "xiao-ble", "xiaowatch_ota")
    )

    val XIAO_NRF54L15 = WatchBoardSpec(
        id = "xiao_nrf54l15",
        displayName = "XIAO nRF54L15",
        shortName = "nRF54L15",
        mcuFamily = "nRF54",
        defaultOtaTransport = OtaTransportKind.MCUMGR_SMP,
        assetTokens = listOf("nrf54l15", "nrf54")
    )

    val XIAO_ESP32C3 = WatchBoardSpec(
        id = "xiao_esp32c3",
        displayName = "XIAO ESP32C3",
        shortName = "ESP32-C3",
        mcuFamily = "ESP32",
        defaultOtaTransport = OtaTransportKind.ESP_BLE_OTA,
        assetTokens = listOf("esp32c3", "esp32-c3")
    )

    val XIAO_ESP32C6 = WatchBoardSpec(
        id = "xiao_esp32c6",
        displayName = "XIAO ESP32C6",
        shortName = "ESP32-C6",
        mcuFamily = "ESP32",
        defaultOtaTransport = OtaTransportKind.MCUMGR_SMP,
        assetTokens = listOf("esp32c6", "esp32-c6")
    )

    val XIAO_ESP32S3 = WatchBoardSpec(
        id = "xiao_esp32s3",
        displayName = "XIAO ESP32S3",
        shortName = "ESP32-S3",
        mcuFamily = "ESP32",
        defaultOtaTransport = OtaTransportKind.ESP_BLE_OTA,
        assetTokens = listOf("esp32s3", "esp32-s3")
    )

    val XIAO_ESP32S31 = WatchBoardSpec(
        id = "xiao_esp32s31",
        displayName = "XIAO ESP32S31",
        shortName = "ESP32-S31",
        mcuFamily = "ESP32",
        defaultOtaTransport = OtaTransportKind.ESP_BLE_OTA,
        assetTokens = listOf("esp32s31", "esp32-s31")
    )

    val XIAO_MG24 = WatchBoardSpec(
        id = "xiao_mg24",
        displayName = "XIAO MG24",
        shortName = "MG24",
        mcuFamily = "EFR32",
        defaultOtaTransport = OtaTransportKind.MCUMGR_SMP,
        assetTokens = listOf("mg24", "efr32")
    )

    val UNKNOWN_XIAO = WatchBoardSpec(
        id = "xiao_unknown",
        displayName = "XIAO Watch",
        shortName = "XIAO",
        mcuFamily = "Unknown",
        defaultOtaTransport = OtaTransportKind.NORDIC_DFU,
        assetTokens = emptyList()
    )

    val KNOWN_BOARDS: List<WatchBoardSpec> = listOf(
        XIAO_NRF52840,
        XIAO_NRF54L15,
        XIAO_ESP32C3,
        XIAO_ESP32C6,
        XIAO_ESP32S3,
        XIAO_ESP32S31,
        XIAO_MG24
    )

    private fun matchKnownToken(raw: String): WatchBoardSpec? {
        val norm = raw.trim().lowercase().replace('-', '_')
        if (norm.isBlank()) return null
        return when {
            norm.contains("nrf54l15") || norm.contains("nrf54") -> XIAO_NRF54L15
            norm.contains("nrf52840") || norm.contains("xiao_ble") -> XIAO_NRF52840
            norm.contains("esp32s31") || norm.contains("esp32_s31") -> XIAO_ESP32S31
            norm.contains("esp32c6") || norm.contains("esp32_c6") -> XIAO_ESP32C6
            norm.contains("esp32c3") || norm.contains("esp32_c3") -> XIAO_ESP32C3
            norm.contains("esp32s3") || norm.contains("esp32_s3") -> XIAO_ESP32S3
            norm.contains("mg24") || norm.contains("efr32") -> XIAO_MG24
            else -> null
        }
    }

    fun resolveBoard(
        boardId: String = "",
        disModel: String = "",
        disHwRev: String = "",
        legacyHwId: String = "",
        hasXwExtensions: Boolean = false
    ): WatchBoardSpec {
        matchKnownToken(boardId)?.let { return it }
        matchKnownToken(disModel)?.let { return it }
        matchKnownToken(disHwRev)?.let { return it }
        matchKnownToken(legacyHwId)?.let { return it }

        if (boardId.isNotBlank()) {
            val clean = boardId.trim()
            return WatchBoardSpec(
                id = clean.lowercase().replace('-', '_'),
                displayName = clean,
                shortName = clean.removePrefix("xiao_").removePrefix("XIAO_"),
                mcuFamily = "Custom",
                defaultOtaTransport = OtaTransportKind.UNKNOWN,
                assetTokens = listOf(clean.lowercase())
            )
        }

        if (hasXwExtensions || legacyHwId.equals("BANGLEJS", ignoreCase = true)) {
            return XIAO_NRF52840
        }
        return UNKNOWN_XIAO
    }

    fun resolveOtaTransport(
        otaHint: String = "",
        board: WatchBoardSpec = XIAO_NRF52840,
        hasLegacyDfu: Boolean = false,
        hasSecureDfu: Boolean = false,
        hasMcumgrSmp: Boolean = false
    ): OtaTransportKind {
        val hint = otaHint.trim().lowercase()
        when {
            hint.contains("dfu") || hint.contains("nordic") -> return OtaTransportKind.NORDIC_DFU
            hint.contains("smp") || hint.contains("mcumgr") || hint.contains("mcuboot") -> return OtaTransportKind.MCUMGR_SMP
            hint.contains("esp") -> return OtaTransportKind.ESP_BLE_OTA
        }
        if (hasMcumgrSmp) return OtaTransportKind.MCUMGR_SMP
        if (hasLegacyDfu || hasSecureDfu) return OtaTransportKind.NORDIC_DFU
        return board.defaultOtaTransport
    }
}
