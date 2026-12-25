package com.xiaowatch.companion.ota

import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothManager
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.Context
import android.net.Uri
import android.os.ParcelUuid
import com.xiaowatch.companion.ble.BleWatchManager
import com.xiaowatch.companion.protocol.WatchProtocol
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull
import no.nordicsemi.android.dfu.DfuProgressListenerAdapter
import no.nordicsemi.android.dfu.DfuServiceController
import no.nordicsemi.android.dfu.DfuServiceInitiator
import no.nordicsemi.android.dfu.DfuServiceListenerHelper
import java.util.Locale

enum class OtaStage {
    IDLE,
    CHECKING,
    UPDATE_AVAILABLE,
    UP_TO_DATE,
    DOWNLOADING,
    REBOOTING_DFU,
    SCANNING_DFU,
    FLASHING,
    COMPLETE,
    ERROR
}

data class OtaUiState(
    val stage: OtaStage = OtaStage.IDLE,
    val installedVersion: String = "",
    val latestRelease: GithubReleaseInfo? = null,
    val downloadPct: Int = 0,
    val flashPct: Int = 0,
    val statusMessage: String = "",
    val errorMessage: String = "",
    val checkedAtMs: Long = 0L
)

/**
 * Orchestrates GitHub release diff-checks and user-confirmed BLE OTA pushes via Nordic DFU.
 */
class OtaUpdateController(
    private val context: Context,
    private val repo: FirmwareUpdateRepository,
    private val ble: BleWatchManager
) {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)

    private val _state = MutableStateFlow(OtaUiState())
    val state: StateFlow<OtaUiState> = _state.asStateFlow()

    @Volatile
    private var dfuController: DfuServiceController? = null

    @Volatile
    private var savedWatchMac: String = ""

    @Volatile
    private var savedWatchName: String = ""

    private val progressListener = object : DfuProgressListenerAdapter() {
        override fun onDeviceConnecting(deviceAddress: String) {
            _state.update { it.copy(stage = OtaStage.FLASHING, statusMessage = "Connecting to DFU bootloader…") }
        }

        override fun onDfuProcessStarting(deviceAddress: String) {
            _state.update { it.copy(stage = OtaStage.FLASHING, flashPct = 0, statusMessage = "Starting firmware upload…") }
        }

        override fun onProgressChanged(
            deviceAddress: String,
            percent: Int,
            speed: Float,
            avgSpeed: Float,
            currentPart: Int,
            partsTotal: Int
        ) {
            _state.update {
                it.copy(
                    stage = OtaStage.FLASHING,
                    flashPct = percent.coerceIn(0, 100),
                    statusMessage = String.format(Locale.US, "Uploading %d%% (%.1f kB/s)", percent, avgSpeed)
                )
            }
        }

        override fun onFirmwareValidating(deviceAddress: String) {
            _state.update { it.copy(statusMessage = "Validating firmware image…") }
        }

        override fun onDfuCompleted(deviceAddress: String) {
            dfuController = null
            _state.update {
                it.copy(
                    stage = OtaStage.COMPLETE,
                    flashPct = 100,
                    installedVersion = it.latestRelease?.version ?: it.installedVersion,
                    statusMessage = "Update complete! Reconnecting to watch…",
                    errorMessage = ""
                )
            }
            if (savedWatchMac.isNotBlank()) {
                scope.launch {
                    delay(2_500L)
                    ble.connect(savedWatchMac, savedWatchName, enableAutoReconnect = true)
                }
            }
        }

        override fun onDfuAborted(deviceAddress: String) {
            dfuController = null
            _state.update {
                it.copy(
                    stage = OtaStage.ERROR,
                    statusMessage = "",
                    errorMessage = "OTA update aborted."
                )
            }
            restoreReconnect()
        }

        override fun onError(deviceAddress: String, error: Int, errorType: Int, message: String?) {
            dfuController = null
            _state.update {
                it.copy(
                    stage = OtaStage.ERROR,
                    statusMessage = "",
                    errorMessage = message?.ifBlank { "DFU error ($error)" } ?: "DFU error ($error)"
                )
            }
            restoreReconnect()
        }
    }

    init {
        DfuServiceListenerHelper.registerProgressListener(context, progressListener)
    }

    fun checkForUpdate(currentWatchVersion: String) {
        val current = currentWatchVersion.trim()
        _state.update {
            it.copy(
                stage = OtaStage.CHECKING,
                installedVersion = current.ifBlank { it.installedVersion },
                statusMessage = "Checking GitHub Releases…",
                errorMessage = ""
            )
        }
        scope.launch {
            repo.fetchLatestRelease().onSuccess { release ->
                val baseline = current.ifBlank { "0.0.0" }
                val isNewer = FirmwareUpdateRepository.compareSemver(release.version, baseline) > 0
                _state.update {
                    it.copy(
                        stage = if (isNewer) OtaStage.UPDATE_AVAILABLE else OtaStage.UP_TO_DATE,
                        installedVersion = current,
                        latestRelease = release,
                        statusMessage = if (isNewer) {
                            "Update ${release.tagName} available"
                        } else {
                            "Up to date (${current.ifBlank { release.tagName }})"
                        },
                        errorMessage = "",
                        checkedAtMs = System.currentTimeMillis()
                    )
                }
            }.onFailure { err ->
                _state.update {
                    it.copy(
                        stage = OtaStage.ERROR,
                        statusMessage = "",
                        errorMessage = err.message ?: "Failed to check GitHub Releases",
                        checkedAtMs = System.currentTimeMillis()
                    )
                }
            }
        }
    }

    fun startOtaPush(release: GithubReleaseInfo) {
        val watchState = ble.liveState.value
        if (!release.hasOtaAsset) {
            _state.update {
                it.copy(
                    stage = OtaStage.ERROR,
                    errorMessage = "Release ${release.tagName} has no OTA .zip asset yet."
                )
            }
            return
        }
        if (!watchState.isConnected) {
            _state.update {
                it.copy(
                    stage = OtaStage.ERROR,
                    errorMessage = "Connect XiaoWatch before pushing an OTA update."
                )
            }
            return
        }
        savedWatchMac = watchState.deviceAddress
        savedWatchName = watchState.deviceName

        scope.launch {
            _state.update {
                it.copy(
                    stage = OtaStage.DOWNLOADING,
                    downloadPct = 0,
                    flashPct = 0,
                    statusMessage = "Downloading ${release.otaZipName}…",
                    errorMessage = ""
                )
            }

            val zipFile = repo.downloadOtaZip(release) { pct ->
                _state.update {
                    it.copy(downloadPct = pct, statusMessage = "Downloading… $pct%")
                }
            }.getOrElse { err ->
                _state.update {
                    it.copy(
                        stage = OtaStage.ERROR,
                        statusMessage = "",
                        errorMessage = err.message ?: "Download failed"
                    )
                }
                return@launch
            }

            _state.update {
                it.copy(stage = OtaStage.REBOOTING_DFU, statusMessage = "Rebooting watch into BLE DFU mode…")
            }
            ble.sendLine(WatchProtocol.buildEnterOta())
            delay(400L)
            ble.disconnect(clearReconnect = true)
            delay(1_500L)

            _state.update {
                it.copy(stage = OtaStage.SCANNING_DFU, statusMessage = "Scanning for DFU bootloader (AdaDFU)…")
            }
            val found = scanForDfuTarget(savedWatchMac, timeoutMs = 15_000L)
            if (found == null) {
                _state.update {
                    it.copy(
                        stage = OtaStage.ERROR,
                        statusMessage = "",
                        errorMessage = "DFU bootloader not found. Confirm watch runs v2.1.0+ firmware."
                    )
                }
                restoreReconnect()
                return@launch
            }

            launchDfu(found.first, found.second, Uri.fromFile(zipFile))
        }
    }

    fun flashLocalZip(dfuMac: String, dfuName: String, zipUri: Uri) {
        launchDfu(dfuMac, dfuName, zipUri)
    }

    private fun launchDfu(dfuMac: String, dfuName: String, zipUri: Uri) {
        _state.update {
            it.copy(
                stage = OtaStage.FLASHING,
                flashPct = 0,
                statusMessage = "Preparing upload to $dfuName…"
            )
        }
        DfuServiceInitiator.createDfuNotificationChannel(context)
        dfuController = DfuServiceInitiator(dfuMac)
            .setDeviceName(dfuName.ifBlank { "AdaDFU" })
            .setKeepBond(false)
            .setPacketsReceiptNotificationsEnabled(true)
            .setPacketsReceiptNotificationsValue(12)
            .setForeground(true)
            .setZip(zipUri)
            .start(context, XiaoWatchDfuService::class.java)
    }

    fun abortOta() {
        runCatching { dfuController?.abort() }
        dfuController = null
        _state.update {
            it.copy(stage = OtaStage.IDLE, statusMessage = "", errorMessage = "OTA cancelled")
        }
        restoreReconnect()
    }

    private fun restoreReconnect() {
        if (savedWatchMac.isNotBlank()) {
            ble.setAutoReconnectTarget(savedWatchMac, true)
        }
    }

    @SuppressLint("MissingPermission")
    private suspend fun scanForDfuTarget(watchMac: String, timeoutMs: Long): Pair<String, String>? {
        val btManager = context.getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager ?: return null
        val adapter: BluetoothAdapter = btManager.adapter ?: return null
        val scanner = adapter.bluetoothLeScanner ?: return null
        if (!ble.hasScanPermission() || !adapter.isEnabled) return null

        val plusOneMac = incrementMacLastByte(watchMac)
        val resultDeferred = CompletableDeferred<Pair<String, String>?>()
        val legacyUuid = ParcelUuid(WatchProtocol.LEGACY_DFU_SERVICE_UUID)
        val secureUuid = ParcelUuid(WatchProtocol.SECURE_DFU_SERVICE_UUID)

        val callback = object : ScanCallback() {
            override fun onScanResult(callbackType: Int, result: ScanResult) {
                val dev = result.device ?: return
                val addr = dev.address ?: return
                val name = runCatching { dev.name }.getOrNull()
                    ?: result.scanRecord?.deviceName
                    ?: ""
                val uuids = result.scanRecord?.serviceUuids.orEmpty()
                val matchesUuid = uuids.contains(legacyUuid) || uuids.contains(secureUuid)
                val matchesName = name.contains("DFU", ignoreCase = true) ||
                    name.contains("AdaDFU", ignoreCase = true) ||
                    name.contains("XIAO", ignoreCase = true)
                val matchesMac = watchMac.isNotBlank() &&
                    (addr.equals(watchMac, ignoreCase = true) ||
                        (plusOneMac != null && addr.equals(plusOneMac, ignoreCase = true)))
                if (matchesUuid || matchesMac || (matchesName && name.contains("DFU", ignoreCase = true))) {
                    resultDeferred.complete(addr to name.ifBlank { "AdaDFU" })
                }
            }
        }

        val settings = ScanSettings.Builder()
            .setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY)
            .build()

        return try {
            scanner.startScan(null, settings, callback)
            withTimeoutOrNull(timeoutMs) { resultDeferred.await() }
        } finally {
            runCatching { scanner.stopScan(callback) }
        }
    }

    private fun incrementMacLastByte(mac: String): String? {
        val parts = mac.split(":")
        if (parts.size != 6) return null
        val last = parts[5].toIntOrNull(16) ?: return null
        val next = (last + 1) and 0xFF
        return (parts.take(5) + String.format(Locale.US, "%02X", next)).joinToString(":")
    }
}
