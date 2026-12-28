package com.xiaowatch.companion.ota

import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.Context
import android.net.Uri
import android.os.Build
import android.os.ParcelUuid
import android.util.Log
import com.xiaowatch.companion.ble.BleWatchManager
import com.xiaowatch.companion.data.AppPreferences
import com.xiaowatch.companion.protocol.OtaTransportKind
import com.xiaowatch.companion.protocol.WatchProtocol
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull
import no.nordicsemi.android.dfu.DfuLogListener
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
    VALIDATING,
    RECONNECTING,
    COMPLETE,
    ERROR
}

data class DfuTransferProfile(
    val requestMtu: Int?,
    val prn: Int,
    val prepareDelayMs: Long,
    val highSpeed: Boolean,
    val bootloaderVersion: String,
    val summaryLabel: String
)

data class OtaUiState(
    val stage: OtaStage = OtaStage.IDLE,
    val installedVersion: String = "",
    val latestRelease: GithubReleaseInfo? = null,
    val downloadPct: Int = 0,
    val flashPct: Int = 0,
    val speedKbps: Float = 0f,
    val targetVersion: String = "",
    val confirmedVersion: String = "",
    val overlayVisible: Boolean = false,
    val statusMessage: String = "",
    val errorMessage: String = "",
    val dfuTrace: List<String> = emptyList(),
    val dfuHighSpeed: Boolean = false,
    val dfuModeLabel: String = "",
    val checkedAtMs: Long = 0L
) {
    val isActive: Boolean
        get() = stage in setOf(
            OtaStage.DOWNLOADING,
            OtaStage.REBOOTING_DFU,
            OtaStage.SCANNING_DFU,
            OtaStage.FLASHING,
            OtaStage.VALIDATING,
            OtaStage.RECONNECTING
        )
}

/**
 * Orchestrates GitHub release diff-checks and user-confirmed BLE OTA pushes via Nordic DFU.
 */
class OtaUpdateController(
    private val context: Context,
    private val repo: FirmwareUpdateRepository,
    private val ble: BleWatchManager,
    private val prefs: AppPreferences
) {
    companion object {
        fun selectDfuProfile(bootloaderVersion: String, pktHasWriteProp: Boolean): DfuTransferProfile {
            val cleanVer = bootloaderVersion.trim()
            val verSupportsFast = cleanVer.isNotBlank() &&
                FirmwareUpdateRepository.compareSemver(cleanVer, "0.7.0") >= 0
            val highSpeed = pktHasWriteProp || verSupportsFast
            val verTag = if (cleanVer.isNotBlank()) "v$cleanVer" else if (highSpeed) "modern" else "v0.6.1"
            return if (highSpeed) {
                DfuTransferProfile(
                    requestMtu = 247,
                    prn = 6,
                    prepareDelayMs = 200L,
                    highSpeed = true,
                    bootloaderVersion = cleanVer,
                    summaryLabel = "High-Speed DFU ($verTag • 244 B/pkt)"
                )
            } else {
                DfuTransferProfile(
                    requestMtu = null,
                    prn = 12,
                    prepareDelayMs = 400L,
                    highSpeed = false,
                    bootloaderVersion = cleanVer,
                    summaryLabel = "Legacy DFU ($verTag • 20 B/pkt)"
                )
            }
        }
    }

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)

    private val _state = MutableStateFlow(OtaUiState())
    val state: StateFlow<OtaUiState> = _state.asStateFlow()

    @Volatile
    private var dfuController: DfuServiceController? = null

    @Volatile
    private var savedWatchMac: String = ""

    @Volatile
    private var savedWatchName: String = ""

    private fun appendTrace(line: String) {
        ble.logOta(line)
        _state.update { st ->
            st.copy(dfuTrace = (st.dfuTrace + line).takeLast(14))
        }
    }

    private val progressListener = object : DfuProgressListenerAdapter() {
        override fun onDeviceConnecting(deviceAddress: String) {
            _state.update { it.copy(stage = OtaStage.FLASHING, statusMessage = "Connecting to watch updater…") }
        }

        override fun onDfuProcessStarting(deviceAddress: String) {
            _state.update {
                val msg = if (it.dfuHighSpeed) {
                    "Starting fast transfer (~1 min)…"
                } else {
                    "Starting transfer (~4–5 min)…"
                }
                it.copy(stage = OtaStage.FLASHING, flashPct = 0, statusMessage = msg)
            }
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
                    speedKbps = avgSpeed,
                    statusMessage = String.format(Locale.US, "Uploading %d%% • %.1f kB/s", percent, avgSpeed)
                )
            }
        }

        override fun onFirmwareValidating(deviceAddress: String) {
            Log.i("XiaoWatchOta", "[$deviceAddress] Validating firmware image")
            appendTrace("Validating firmware image")
            _state.update {
                it.copy(
                    stage = OtaStage.VALIDATING,
                    flashPct = 100,
                    statusMessage = "Watch is verifying & writing firmware…"
                )
            }
        }

        override fun onDeviceDisconnecting(deviceAddress: String) {
            _state.update { st ->
                if (st.stage == OtaStage.FLASHING || st.stage == OtaStage.VALIDATING) {
                    st.copy(
                        stage = OtaStage.VALIDATING,
                        flashPct = 100,
                        statusMessage = "Finalizing installation on watch…"
                    )
                } else {
                    st
                }
            }
        }

        override fun onDfuCompleted(deviceAddress: String) {
            Log.i("XiaoWatchOta", "[$deviceAddress] DFU upload completed; waiting for reconnect")
            appendTrace("DFU upload completed; reconnecting")
            dfuController = null
            _state.update {
                it.copy(
                    stage = OtaStage.RECONNECTING,
                    flashPct = 100,
                    statusMessage = "Watch is rebooting into new firmware… Waiting for BLE reconnect…",
                    errorMessage = ""
                )
            }
            scope.launch {
                delay(2_500L)
                if (savedWatchMac.isNotBlank()) {
                    ble.connect(savedWatchMac, savedWatchName, enableAutoReconnect = true)
                }
                val reconnected = withTimeoutOrNull(25_000L) {
                    ble.liveState.first { it.isConnected && it.xwVersion.isNotBlank() }
                }
                if (reconnected != null) {
                    UpdateNotificationManager.cancelWatchUpdateNotification(context)
                    _state.update {
                        it.copy(
                            stage = OtaStage.COMPLETE,
                            confirmedVersion = reconnected.xwVersion,
                            installedVersion = reconnected.xwVersion,
                            statusMessage = "XiaoWatch is now running v${reconnected.xwVersion}!",
                            errorMessage = ""
                        )
                    }
                } else {
                    _state.update {
                        it.copy(
                            stage = OtaStage.COMPLETE,
                            installedVersion = it.targetVersion.ifBlank { it.installedVersion },
                            statusMessage = "Upload finished! Watch is still restarting — verify version on Dashboard once reconnected.",
                            errorMessage = ""
                        )
                    }
                }
            }
        }

        override fun onDfuAborted(deviceAddress: String) {
            Log.w("XiaoWatchOta", "[$deviceAddress] DFU aborted")
            appendTrace("DFU aborted")
            dfuController = null
            _state.update {
                it.copy(
                    stage = OtaStage.ERROR,
                    overlayVisible = true,
                    statusMessage = "",
                    errorMessage = "OTA update aborted."
                )
            }
            restoreReconnect()
        }

        override fun onError(deviceAddress: String, error: Int, errorType: Int, message: String?) {
            Log.e("XiaoWatchOta", "[$deviceAddress] DFU error=$error type=$errorType msg=$message")
            appendTrace("ERR=$error type=$errorType msg=${message ?: "null"}")
            dfuController = null
            _state.update {
                it.copy(
                    stage = OtaStage.ERROR,
                    overlayVisible = true,
                    statusMessage = "",
                    errorMessage = message?.ifBlank { "DFU error ($error)" } ?: "DFU error ($error)"
                )
            }
            restoreReconnect()
        }
    }

    private val logListener = DfuLogListener { deviceAddress, level, message ->
        Log.i("XiaoWatchOta", "[$deviceAddress][$level] $message")
        val shortMsg = if (message.length > 96) message.take(93) + "…" else message
        val line = "[$level] $shortMsg"
        ble.logOta(line)
        if (level >= 5) {
            _state.update { st ->
                st.copy(dfuTrace = (st.dfuTrace + line).takeLast(14))
            }
        }
    }

    init {
        DfuServiceListenerHelper.registerProgressListener(context, progressListener)
        DfuServiceListenerHelper.registerLogListener(context, logListener)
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
                if (isNewer && current.isNotBlank()) {
                    val userPrefs = prefs.prefsFlow.first()
                    if (UpdateNotificationManager.shouldNotifyUpdate(
                            latestVersion = release.version,
                            installedVersion = current,
                            lastNotifiedVersion = userPrefs.lastNotifiedFwVersion,
                            enabled = userPrefs.updateNotificationsEnabled
                        )
                    ) {
                        if (UpdateNotificationManager.notifyWatchFirmwareUpdate(
                                context,
                                release,
                                current
                            )
                        ) {
                            prefs.setLastNotifiedFwVersion(release.version)
                        }
                    }
                } else if (!isNewer) {
                    UpdateNotificationManager.cancelWatchUpdateNotification(context)
                }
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

    fun startOtaPush(
        release: GithubReleaseInfo,
        fallbackMac: String = "",
        fallbackName: String = ""
    ) {
        UpdateNotificationManager.cancelWatchUpdateNotification(context)
        val watchState = ble.liveState.value
        val boardSpec = watchState.boardSpec
        val transport = watchState.otaTransport
        if (transport != OtaTransportKind.NORDIC_DFU) {
            _state.update {
                it.copy(
                    stage = OtaStage.ERROR,
                    overlayVisible = true,
                    errorMessage = "${boardSpec.displayName} uses ${transport.label}, which is not yet supported in this app version."
                )
            }
            return
        }
        val selectedAsset = release.selectFirmwareAsset(boardSpec)
        if (selectedAsset == null) {
            _state.update {
                it.copy(
                    stage = OtaStage.ERROR,
                    overlayVisible = true,
                    errorMessage = "Release ${release.tagName} has no OTA package for ${boardSpec.shortName}."
                )
            }
            return
        }
        savedWatchMac = watchState.deviceAddress.ifBlank { fallbackMac }
        savedWatchName = watchState.deviceName.ifBlank { fallbackName }

        scope.launch {
            _state.update {
                it.copy(
                    stage = OtaStage.DOWNLOADING,
                    downloadPct = 0,
                    flashPct = 0,
                    speedKbps = 0f,
                    targetVersion = release.version,
                    confirmedVersion = "",
                    overlayVisible = true,
                    statusMessage = "Downloading ${selectedAsset.name}…",
                    errorMessage = "",
                    dfuTrace = emptyList(),
                    dfuHighSpeed = false,
                    dfuModeLabel = ""
                )
            }

            val zipFile = repo.downloadOtaZip(
                info = release,
                onProgress = { pct ->
                    _state.update {
                        it.copy(downloadPct = pct, statusMessage = "Downloading… $pct%")
                    }
                },
                assetOverride = selectedAsset
            ).getOrElse { err ->
                _state.update {
                    it.copy(
                        stage = OtaStage.ERROR,
                        overlayVisible = true,
                        statusMessage = "",
                        errorMessage = err.message ?: "Download failed"
                    )
                }
                return@launch
            }

            if (watchState.isConnected) {
                _state.update {
                    it.copy(stage = OtaStage.REBOOTING_DFU, statusMessage = "Preparing watch for update…")
                }
                ble.sendLine(WatchProtocol.buildEnterOta())
                delay(700L)
                ble.disconnect(clearReconnect = true)
                delay(1_500L)
                _state.update {
                    it.copy(stage = OtaStage.SCANNING_DFU, statusMessage = "Connecting to watch updater…")
                }
            } else {
                _state.update {
                    it.copy(stage = OtaStage.SCANNING_DFU, statusMessage = "Searching for watch updater…")
                }
            }

            val found = scanForDfuTarget(savedWatchMac, timeoutMs = 15_000L)
            if (found == null) {
                Log.w("XiaoWatchOta", "AdaDFU target not found (savedMac=$savedWatchMac)")
                _state.update {
                    it.copy(
                        stage = OtaStage.ERROR,
                        overlayVisible = true,
                        statusMessage = "",
                        errorMessage = "DFU bootloader not found. Confirm watch runs v2.1.0+ firmware."
                    )
                }
                restoreReconnect()
                return@launch
            }

            Log.i("XiaoWatchOta", "Found DFU target ${found.second} (${found.first}); probing capabilities")
            val profile = probeDfuCapabilities(found.first)
            Log.i("XiaoWatchOta", "Selected profile: ${profile.summaryLabel} mtu=${profile.requestMtu} prn=${profile.prn}")
            launchDfu(found.first, found.second, Uri.fromFile(zipFile), profile)
        }
    }

    fun flashLocalZip(dfuMac: String, dfuName: String, zipUri: Uri) {
        scope.launch {
            val profile = probeDfuCapabilities(dfuMac)
            launchDfu(dfuMac, dfuName, zipUri, profile)
        }
    }

    @SuppressLint("MissingPermission")
    private suspend fun probeDfuCapabilities(dfuMac: String): DfuTransferProfile {
        val btManager = context.getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager
            ?: return selectDfuProfile("", false)
        val adapter = btManager.adapter ?: return selectDfuProfile("", false)
        if (!ble.hasConnectPermission() || !adapter.isEnabled) {
            return selectDfuProfile("", false)
        }
        val device = runCatching { adapter.getRemoteDevice(dfuMac) }.getOrNull()
            ?: return selectDfuProfile("", false)

        val done = CompletableDeferred<Pair<String, Boolean>>()
        var probeGatt: BluetoothGatt? = null
        var pktHasWrite = false

        val callback = object : BluetoothGattCallback() {
            override fun onConnectionStateChange(gatt: BluetoothGatt, status: Int, newState: Int) {
                if (newState == BluetoothProfile.STATE_CONNECTED && status == BluetoothGatt.GATT_SUCCESS) {
                    runCatching { gatt.discoverServices() }
                        .onFailure { done.complete("" to false) }
                } else if (newState == BluetoothProfile.STATE_DISCONNECTED) {
                    done.complete("" to pktHasWrite)
                }
            }

            override fun onServicesDiscovered(gatt: BluetoothGatt, status: Int) {
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    done.complete("" to false)
                    return
                }
                val dfuSvc = gatt.getService(WatchProtocol.LEGACY_DFU_SERVICE_UUID)
                val pktChar = dfuSvc?.getCharacteristic(WatchProtocol.LEGACY_DFU_PACKET_CHAR_UUID)
                pktHasWrite = pktChar != null &&
                    (pktChar.properties and BluetoothGattCharacteristic.PROPERTY_WRITE) != 0

                val disSvc = gatt.getService(WatchProtocol.DIS_SERVICE_UUID)
                val fwChar = disSvc?.getCharacteristic(WatchProtocol.DIS_FW_REV_CHAR_UUID)
                if (fwChar != null) {
                    val started = runCatching { gatt.readCharacteristic(fwChar) }.getOrDefault(false)
                    if (!started) done.complete("" to pktHasWrite)
                } else {
                    done.complete("" to pktHasWrite)
                }
            }

            override fun onCharacteristicRead(
                gatt: BluetoothGatt,
                characteristic: BluetoothGattCharacteristic,
                value: ByteArray,
                status: Int
            ) {
                val ver = if (status == BluetoothGatt.GATT_SUCCESS &&
                    characteristic.uuid == WatchProtocol.DIS_FW_REV_CHAR_UUID
                ) {
                    String(value, Charsets.UTF_8).trim('\u0000', ' ', '\r', '\n')
                } else ""
                done.complete(ver to pktHasWrite)
            }

            @Deprecated("Deprecated in API 33")
            @Suppress("DEPRECATION")
            override fun onCharacteristicRead(
                gatt: BluetoothGatt,
                characteristic: BluetoothGattCharacteristic,
                status: Int
            ) {
                val ver = if (status == BluetoothGatt.GATT_SUCCESS &&
                    characteristic.uuid == WatchProtocol.DIS_FW_REV_CHAR_UUID
                ) {
                    characteristic.value?.let { String(it, Charsets.UTF_8).trim('\u0000', ' ', '\r', '\n') }.orEmpty()
                } else ""
                done.complete(ver to pktHasWrite)
            }
        }

        return try {
            probeGatt = runCatching {
                device.connectGatt(context, false, callback, BluetoothDevice.TRANSPORT_LE)
            }.getOrNull()
            val result = if (probeGatt != null) {
                withTimeoutOrNull(3_500L) { done.await() }
            } else null
            selectDfuProfile(result?.first.orEmpty(), result?.second ?: false)
        } catch (t: Throwable) {
            Log.w("XiaoWatchOta", "Bootloader capability probe failed: ${t.message}")
            selectDfuProfile("", false)
        } finally {
            runCatching { probeGatt?.disconnect() }
            runCatching { probeGatt?.close() }
            delay(450L)
        }
    }

    private fun launchDfu(dfuMac: String, dfuName: String, zipUri: Uri, profile: DfuTransferProfile) {
        val mtuDesc = profile.requestMtu?.toString() ?: "off"
        Log.i("XiaoWatchOta", "Launching DFU for $dfuName ($dfuMac) mtu=$mtuDesc PRN=${profile.prn} delay=${profile.prepareDelayMs}ms")
        appendTrace("Launch DFU $dfuName mtu=$mtuDesc prn=${profile.prn} (${profile.summaryLabel})")
        _state.update {
            it.copy(
                stage = OtaStage.FLASHING,
                flashPct = 0,
                dfuHighSpeed = profile.highSpeed,
                dfuModeLabel = profile.summaryLabel,
                statusMessage = "Preparing upload to $dfuName…"
            )
        }
        DfuServiceInitiator.createDfuNotificationChannel(context)
        val initiator = DfuServiceInitiator(dfuMac)
            .setDeviceName(dfuName.ifBlank { "AdaDFU" })
            .setKeepBond(false)
            .setPacketsReceiptNotificationsEnabled(true)
            .setPacketsReceiptNotificationsValue(profile.prn)
            .setPrepareDataObjectDelay(profile.prepareDelayMs)
            .setForeground(true)
            .setZip(zipUri)
        if (profile.requestMtu != null) {
            initiator.setMtu(profile.requestMtu)
        } else {
            initiator.disableMtuRequest()
        }
        dfuController = initiator.start(context, XiaoWatchDfuService::class.java)
    }

    fun abortOta() {
        runCatching { dfuController?.abort() }
        dfuController = null
        _state.update {
            it.copy(stage = OtaStage.IDLE, overlayVisible = false, statusMessage = "", errorMessage = "OTA cancelled")
        }
        restoreReconnect()
    }

    fun dismissOverlay() {
        _state.update { st ->
            if (st.stage == OtaStage.COMPLETE) {
                st.copy(overlayVisible = false, stage = OtaStage.UP_TO_DATE)
            } else {
                st.copy(overlayVisible = false)
            }
        }
    }

    fun showOverlay() {
        _state.update { it.copy(overlayVisible = true) }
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
