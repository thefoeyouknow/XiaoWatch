package com.xiaowatch.companion.ble

import android.Manifest
import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.BluetoothStatusCodes
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.Context
import android.content.pm.PackageManager
import android.os.Build
import android.os.ParcelUuid
import android.util.Log
import androidx.core.content.ContextCompat
import com.xiaowatch.companion.protocol.OtaTransportKind
import com.xiaowatch.companion.protocol.WatchAlarm
import com.xiaowatch.companion.protocol.WatchBoardSpec
import com.xiaowatch.companion.protocol.WatchConfig
import com.xiaowatch.companion.protocol.WatchDiag
import com.xiaowatch.companion.protocol.WatchEvent
import com.xiaowatch.companion.protocol.WatchHardware
import com.xiaowatch.companion.protocol.WatchProtocol
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

enum class BleConnectionState {
    DISCONNECTED,
    SCANNING,
    CONNECTING,
    DISCOVERING,
    CONNECTED
}

data class ScannedWatch(
    val address: String,
    val name: String,
    val rssi: Int
)

data class ConsoleEntry(
    val timestamp: String,
    val direction: String, // "TX", "RX", "SYS"
    val text: String
)

data class WatchLiveState(
    val connectionState: BleConnectionState = BleConnectionState.DISCONNECTED,
    val deviceAddress: String = "",
    val deviceName: String = "",
    val rssi: Int = 0,
    val mtu: Int = 23,
    val firmwareVersion: String = "",
    val hardwareId: String = "",
    val disModel: String = "",
    val disHwRev: String = "",
    val hasLegacyDfuService: Boolean = false,
    val hasSecureDfuService: Boolean = false,
    val hasMcumgrSmpService: Boolean = false,
    val batteryPct: Int = -1,
    val charging: Boolean = false,
    val lastRealtimeStepsDelta: Int = 0,
    val latestHrm: Int = 0,
    val actFetchActive: Boolean = false,
    val actFetchBucketsReceived: Int = 0,
    val lastSyncTimeMs: Long = 0L,
    val lastWeatherSyncMs: Long = 0L,
    val lastCalendarSyncMs: Long = 0L,
    val supportsXwExtensions: Boolean = false,
    val xwVersion: String = "",
    val config: WatchConfig = WatchConfig(),
    val alarms: List<WatchAlarm> = listOf(
        WatchAlarm(0, 7, 0, false, true),
        WatchAlarm(1, 8, 0, false, true),
        WatchAlarm(2, 9, 0, false, true)
    ),
    val diag: WatchDiag? = null,
    val lastError: String = ""
) {
    val isConnected: Boolean get() = connectionState == BleConnectionState.CONNECTED

    val boardSpec: WatchBoardSpec
        get() = WatchHardware.resolveBoard(
            boardId = config.boardId.ifBlank { diag?.boardId.orEmpty() },
            disModel = disModel,
            disHwRev = disHwRev,
            legacyHwId = hardwareId,
            hasXwExtensions = supportsXwExtensions
        )

    val otaTransport: OtaTransportKind
        get() = WatchHardware.resolveOtaTransport(
            otaHint = config.otaTransport.ifBlank { diag?.otaTransport.orEmpty() },
            board = boardSpec,
            hasLegacyDfu = hasLegacyDfuService,
            hasSecureDfu = hasSecureDfuService,
            hasMcumgrSmp = hasMcumgrSmpService
        )
}

/**
 * Thread-safe, coroutine-backed BLE Nordic UART Service (NUS) client.
 * Handles MTU negotiation, serialized GATT writes, chunking, line-buffered RX,
 * and reliable auto-reconnect tailored to XiaoWatch's slow-advertising sleep mode.
 */
class BleWatchManager(private val context: Context) {

    private val tag = "BleWatchManager"
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)

    private val btManager: BluetoothManager? =
        context.getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager
    private val btAdapter: BluetoothAdapter? get() = btManager?.adapter

    private val _liveState = MutableStateFlow(WatchLiveState())
    val liveState: StateFlow<WatchLiveState> = _liveState.asStateFlow()

    private val _scanResults = MutableStateFlow<List<ScannedWatch>>(emptyList())
    val scanResults: StateFlow<List<ScannedWatch>> = _scanResults.asStateFlow()

    private val _console = MutableStateFlow<List<ConsoleEntry>>(emptyList())
    val console: StateFlow<List<ConsoleEntry>> = _console.asStateFlow()

    private val _events = MutableSharedFlow<WatchEvent>(extraBufferCapacity = 64)
    val events: SharedFlow<WatchEvent> = _events.asSharedFlow()

    @Volatile
    private var gatt: BluetoothGatt? = null

    @Volatile
    private var rxChar: BluetoothGattCharacteristic? = null

    @Volatile
    private var txChar: BluetoothGattCharacteristic? = null

    @Volatile
    private var negotiatedMtu: Int = 23

    @Volatile
    private var userDisconnectRequested = false

    @Volatile
    private var autoReconnectTargetMac: String = ""

    private var writeAck: CompletableDeferred<Boolean>? = null
    private val writeQueue = Channel<ByteArray>(capacity = 128)
    private val rxLineBuffer = StringBuilder(WatchProtocol.RX_MAX_LINE_BYTES)
    private val rxLock = Any()

    private var scanTimeoutJob: Job? = null
    private var reconnectJob: Job? = null
    private var rssiJob: Job? = null
    private val consoleTimeFmt = SimpleDateFormat("HH:mm:ss", Locale.US)

    init {
        scope.launch {
            for (chunk in writeQueue) {
                performSerializedWrite(chunk)
            }
        }
    }

    fun hasScanPermission(): Boolean {
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            ContextCompat.checkSelfPermission(
                context, Manifest.permission.BLUETOOTH_SCAN
            ) == PackageManager.PERMISSION_GRANTED
        } else {
            true
        }
    }

    fun hasConnectPermission(): Boolean {
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            ContextCompat.checkSelfPermission(
                context, Manifest.permission.BLUETOOTH_CONNECT
            ) == PackageManager.PERMISSION_GRANTED
        } else {
            true
        }
    }

    fun isBluetoothEnabled(): Boolean = btAdapter?.isEnabled == true

    private fun logConsole(dir: String, text: String) {
        val ts = synchronized(consoleTimeFmt) { consoleTimeFmt.format(Date()) }
        val entry = ConsoleEntry(ts, dir, text.trimEnd('\r', '\n'))
        _console.update { cur ->
            if (cur.size >= 200) cur.drop(cur.size - 199) + entry else cur + entry
        }
    }

    fun clearConsole() {
        _console.value = emptyList()
    }

    fun logOta(text: String) {
        logConsole("OTA", text)
    }

    @SuppressLint("MissingPermission")
    fun startScan(timeoutMs: Long = 12_000L) {
        if (!hasScanPermission() || !isBluetoothEnabled()) {
            _liveState.update { it.copy(lastError = "Bluetooth permission or radio unavailable") }
            logConsole("SYS", "Scan blocked: BT disabled or permission missing")
            return
        }
        val scanner = btAdapter?.bluetoothLeScanner ?: return
        stopScan()
        _scanResults.value = emptyList()
        _liveState.update {
            if (!it.isConnected) it.copy(connectionState = BleConnectionState.SCANNING, lastError = "")
            else it.copy(lastError = "")
        }

        val filters = listOf(
            ScanFilter.Builder()
                .setServiceUuid(ParcelUuid(WatchProtocol.NUS_SERVICE_UUID))
                .build()
        )
        val settings = ScanSettings.Builder()
            .setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY)
            .build()

        runCatching {
            // Also include an unfiltered fallback scan if needed via name check in callback
            scanner.startScan(filters, settings, scanCallback)
            logConsole("SYS", "Scanning for XiaoWatch (NUS UUID)...")
        }.onFailure { err ->
            Log.e(tag, "Scan failed", err)
            _liveState.update {
                it.copy(
                    connectionState = BleConnectionState.DISCONNECTED,
                    lastError = err.message ?: "Scan failed"
                )
            }
            return
        }

        scanTimeoutJob = scope.launch {
            delay(timeoutMs)
            stopScan()
        }
    }

    @SuppressLint("MissingPermission")
    fun stopScan() {
        scanTimeoutJob?.cancel()
        scanTimeoutJob = null
        if (hasScanPermission() && isBluetoothEnabled()) {
            runCatching { btAdapter?.bluetoothLeScanner?.stopScan(scanCallback) }
        }
        _liveState.update {
            if (it.connectionState == BleConnectionState.SCANNING) {
                it.copy(connectionState = BleConnectionState.DISCONNECTED)
            } else it
        }
    }

    private val scanCallback = object : ScanCallback() {
        @SuppressLint("MissingPermission")
        override fun onScanResult(callbackType: Int, result: ScanResult) {
            val device = result.device ?: return
            val addr = device.address ?: return
            val rawName = runCatching { device.name }.getOrNull()
                ?: result.scanRecord?.deviceName
                ?: "Unknown BLE"
            val item = ScannedWatch(addr, rawName, result.rssi)
            _scanResults.update { list ->
                val filtered = list.filterNot { it.address == addr }
                (filtered + item).sortedByDescending { it.rssi }
            }
        }

        override fun onScanFailed(errorCode: Int) {
            logConsole("SYS", "BLE scan failed (code=$errorCode)")
            _liveState.update {
                it.copy(
                    connectionState = BleConnectionState.DISCONNECTED,
                    lastError = "Scan failed (code $errorCode)"
                )
            }
        }
    }

    @SuppressLint("MissingPermission")
    fun connect(address: String, nameHint: String = "", enableAutoReconnect: Boolean = true) {
        if (address.isBlank()) return
        if (!hasConnectPermission() || !isBluetoothEnabled()) {
            _liveState.update { it.copy(lastError = "Bluetooth Connect permission or radio required") }
            return
        }
        stopScan()
        reconnectJob?.cancel()
        userDisconnectRequested = false
        if (enableAutoReconnect) {
            autoReconnectTargetMac = address
        }

        val adapter = btAdapter ?: return
        val device = runCatching { adapter.getRemoteDevice(address) }.getOrNull() ?: return

        closeGattOnly()
        synchronized(rxLock) { rxLineBuffer.setLength(0) }
        negotiatedMtu = 23

        val displayName = nameHint.ifBlank {
            runCatching { device.name }.getOrNull().orEmpty().ifBlank { WatchProtocol.DEFAULT_DEVICE_NAME }
        }
        _liveState.update {
            it.copy(
                connectionState = BleConnectionState.CONNECTING,
                deviceAddress = address,
                deviceName = displayName,
                lastError = ""
            )
        }
        logConsole("SYS", "Connecting to $displayName ($address)...")

        gatt = device.connectGatt(
            context,
            false,
            gattCallback,
            BluetoothDevice.TRANSPORT_LE
        )
    }

    fun disconnect(clearReconnect: Boolean = true) {
        userDisconnectRequested = clearReconnect
        if (clearReconnect) {
            autoReconnectTargetMac = ""
        }
        reconnectJob?.cancel()
        rssiJob?.cancel()
        closeGattOnly()
        _liveState.update {
            it.copy(
                connectionState = BleConnectionState.DISCONNECTED,
                rssi = 0,
                actFetchActive = false
            )
        }
        logConsole("SYS", "Disconnected")
    }

    fun setAutoReconnectTarget(mac: String, enabled: Boolean) {
        autoReconnectTargetMac = if (enabled) mac else ""
    }

    @SuppressLint("MissingPermission")
    private fun closeGattOnly() {
        val old = gatt
        gatt = null
        rxChar = null
        txChar = null
        writeAck?.complete(false)
        writeAck = null
        if (old != null && hasConnectPermission()) {
            runCatching { old.disconnect() }
            runCatching { old.close() }
        }
    }

    private fun scheduleReconnect() {
        val target = autoReconnectTargetMac
        if (userDisconnectRequested || target.isBlank()) return
        reconnectJob?.cancel()
        reconnectJob = scope.launch {
            // Watch advertises every 1000-1280 ms in sleep; retry gently with bounded backoff.
            var delayMs = 2_500L
            while (!userDisconnectRequested && autoReconnectTargetMac == target && !_liveState.value.isConnected) {
                delay(delayMs)
                if (!isBluetoothEnabled() || !hasConnectPermission()) {
                    delayMs = 10_000L
                    continue
                }
                if (_liveState.value.connectionState == BleConnectionState.DISCONNECTED) {
                    connect(target, _liveState.value.deviceName, enableAutoReconnect = true)
                }
                delayMs = (delayMs * 2).coerceAtMost(20_000L)
            }
        }
    }

    fun sendLine(line: String): Boolean {
        if (!_liveState.value.isConnected || rxChar == null) return false
        val normalized = if (line.endsWith("\n")) line else "$line\n"
        logConsole("TX", normalized.replace("\u0010", "\\x10"))
        val bytes = normalized.toByteArray(Charsets.UTF_8)
        val payloadChunkSize = (negotiatedMtu - 3).coerceAtLeast(20)
        var offset = 0
        while (offset < bytes.size) {
            val end = minOf(offset + payloadChunkSize, bytes.size)
            val chunk = bytes.copyOfRange(offset, end)
            if (writeQueue.trySend(chunk).isFailure) {
                logConsole("SYS", "TX queue full; dropped chunk")
                return false
            }
            offset = end
        }
        return true
    }

    @SuppressLint("MissingPermission")
    private suspend fun performSerializedWrite(chunk: ByteArray) {
        val g = gatt ?: return
        val ch = rxChar ?: return
        if (!hasConnectPermission()) return

        val ack = CompletableDeferred<Boolean>()
        writeAck = ack
        val writeType = if ((ch.properties and BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE) != 0) {
            BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE
        } else {
            BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
        }

        val started = runCatching {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                g.writeCharacteristic(ch, chunk, writeType) == BluetoothStatusCodes.SUCCESS
            } else {
                @Suppress("DEPRECATION")
                ch.value = chunk
                @Suppress("DEPRECATION")
                ch.writeType = writeType
                @Suppress("DEPRECATION")
                g.writeCharacteristic(ch)
            }
        }.getOrDefault(false)

        if (!started) {
            writeAck = null
            return
        }
        // Wait for onCharacteristicWrite callback (short timeout handles write-without-response quirks)
        withTimeoutOrNull(1_500L) { ack.await() }
        writeAck = null
        // Gentle spacing matches watch's 50-100ms awake / 150-200ms sleep connection interval
        delay(20L)
    }

    fun markWeatherSynced() {
        _liveState.update { it.copy(lastWeatherSyncMs = System.currentTimeMillis()) }
    }

    fun markCalendarSynced() {
        _liveState.update { it.copy(lastCalendarSyncMs = System.currentTimeMillis()) }
    }

    fun markTimeSynced() {
        _liveState.update { it.copy(lastSyncTimeMs = System.currentTimeMillis()) }
    }

    private val gattCallback = object : BluetoothGattCallback() {
        @SuppressLint("MissingPermission")
        override fun onConnectionStateChange(gatt: BluetoothGatt, status: Int, newState: Int) {
            if (newState == BluetoothProfile.STATE_CONNECTED && status == BluetoothGatt.GATT_SUCCESS) {
                reconnectJob?.cancel()
                _liveState.update { it.copy(connectionState = BleConnectionState.DISCOVERING, lastError = "") }
                logConsole("SYS", "Connected -> requesting MTU 247")
                scope.launch {
                    delay(200L)
                    if (hasConnectPermission()) {
                        val reqOk = runCatching { gatt.requestMtu(247) }.getOrDefault(false)
                        if (!reqOk) {
                            runCatching { gatt.discoverServices() }
                        }
                    }
                }
            } else if (newState == BluetoothProfile.STATE_DISCONNECTED) {
                rssiJob?.cancel()
                val errMsg = if (status != 0) "Disconnected (status $status)" else ""
                logConsole("SYS", "Disconnected (status=0x${status.toString(16)})")
                closeGattOnly()
                _liveState.update {
                    it.copy(
                        connectionState = BleConnectionState.DISCONNECTED,
                        rssi = 0,
                        actFetchActive = false,
                        lastError = errMsg
                    )
                }
                scheduleReconnect()
            }
        }

        @SuppressLint("MissingPermission")
        override fun onMtuChanged(gatt: BluetoothGatt, mtu: Int, status: Int) {
            negotiatedMtu = if (status == BluetoothGatt.GATT_SUCCESS) mtu else 23
            _liveState.update { it.copy(mtu = negotiatedMtu) }
            logConsole("SYS", "MTU negotiated: $negotiatedMtu")
            if (hasConnectPermission()) {
                runCatching { gatt.discoverServices() }
            }
        }

        @SuppressLint("MissingPermission")
        override fun onServicesDiscovered(gatt: BluetoothGatt, status: Int) {
            if (status != BluetoothGatt.GATT_SUCCESS) {
                logConsole("SYS", "Service discovery failed (status=$status)")
                disconnect(clearReconnect = false)
                scheduleReconnect()
                return
            }
            val nus = gatt.getService(WatchProtocol.NUS_SERVICE_UUID)
            if (nus == null) {
                logConsole("SYS", "NUS service not found on device")
                _liveState.update { it.copy(lastError = "Device does not expose XiaoWatch NUS service") }
                disconnect(clearReconnect = true)
                return
            }
            rxChar = nus.getCharacteristic(WatchProtocol.NUS_RX_CHAR_UUID)
            txChar = nus.getCharacteristic(WatchProtocol.NUS_TX_CHAR_UUID)
            val tx = txChar
            if (rxChar == null || tx == null) {
                logConsole("SYS", "NUS TX/RX characteristics missing")
                disconnect(clearReconnect = true)
                return
            }

            val hasLegacyDfu = gatt.getService(WatchProtocol.LEGACY_DFU_SERVICE_UUID) != null
            val hasSecureDfu = gatt.getService(WatchProtocol.SECURE_DFU_SERVICE_UUID) != null
            val hasMcumgrSmp = gatt.getService(WatchProtocol.MCUMGR_SMP_SERVICE_UUID) != null
            _liveState.update {
                it.copy(
                    hasLegacyDfuService = hasLegacyDfu,
                    hasSecureDfuService = hasSecureDfu,
                    hasMcumgrSmpService = hasMcumgrSmp
                )
            }

            if (hasConnectPermission()) {
                gatt.setCharacteristicNotification(tx, true)
                val cccd = tx.getDescriptor(WatchProtocol.CCCD_UUID)
                if (cccd != null) {
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                        gatt.writeDescriptor(cccd, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE)
                    } else {
                        @Suppress("DEPRECATION")
                        cccd.value = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
                        @Suppress("DEPRECATION")
                        gatt.writeDescriptor(cccd)
                    }
                } else {
                    markReady(gatt)
                }
            }
        }

        override fun onDescriptorWrite(
            gatt: BluetoothGatt,
            descriptor: BluetoothGattDescriptor,
            status: Int
        ) {
            if (descriptor.uuid == WatchProtocol.CCCD_UUID) {
                if (status == BluetoothGatt.GATT_SUCCESS) {
                    markReady(gatt)
                    readDisMetadata(gatt)
                } else {
                    logConsole("SYS", "CCCD enable failed (status=$status)")
                }
            }
        }

        override fun onCharacteristicRead(
            gatt: BluetoothGatt,
            characteristic: BluetoothGattCharacteristic,
            value: ByteArray,
            status: Int
        ) {
            handleDisCharacteristicRead(gatt, characteristic.uuid, value, status)
        }

        @Deprecated("Deprecated in API 33")
        @Suppress("DEPRECATION")
        override fun onCharacteristicRead(
            gatt: BluetoothGatt,
            characteristic: BluetoothGattCharacteristic,
            status: Int
        ) {
            handleDisCharacteristicRead(gatt, characteristic.uuid, characteristic.value ?: ByteArray(0), status)
        }

        override fun onCharacteristicWrite(
            gatt: BluetoothGatt,
            characteristic: BluetoothGattCharacteristic,
            status: Int
        ) {
            writeAck?.complete(status == BluetoothGatt.GATT_SUCCESS)
        }

        // Android 13+ callback
        override fun onCharacteristicChanged(
            gatt: BluetoothGatt,
            characteristic: BluetoothGattCharacteristic,
            value: ByteArray
        ) {
            if (characteristic.uuid == WatchProtocol.NUS_TX_CHAR_UUID) {
                onRxBytes(value)
            }
        }

        // Pre-Android 13 callback
        @Suppress("DEPRECATION")
        @Deprecated("Deprecated in API 33")
        override fun onCharacteristicChanged(
            gatt: BluetoothGatt,
            characteristic: BluetoothGattCharacteristic
        ) {
            if (characteristic.uuid == WatchProtocol.NUS_TX_CHAR_UUID) {
                characteristic.value?.let { onRxBytes(it) }
            }
        }

        override fun onReadRemoteRssi(gatt: BluetoothGatt, rssi: Int, status: Int) {
            if (status == BluetoothGatt.GATT_SUCCESS) {
                _liveState.update { it.copy(rssi = rssi) }
            }
        }
    }

    @SuppressLint("MissingPermission")
    private fun readDisMetadata(gatt: BluetoothGatt) {
        if (!hasConnectPermission()) return
        val dis = gatt.getService(WatchProtocol.DIS_SERVICE_UUID) ?: return
        val modelChar = dis.getCharacteristic(WatchProtocol.DIS_MODEL_CHAR_UUID)
        if (modelChar != null) {
            runCatching { gatt.readCharacteristic(modelChar) }
            return
        }
        val hwChar = dis.getCharacteristic(WatchProtocol.DIS_HW_REV_CHAR_UUID)
        if (hwChar != null) {
            runCatching { gatt.readCharacteristic(hwChar) }
        }
    }

    @SuppressLint("MissingPermission")
    private fun handleDisCharacteristicRead(
        gatt: BluetoothGatt,
        uuid: java.util.UUID,
        value: ByteArray,
        status: Int
    ) {
        if (status == BluetoothGatt.GATT_SUCCESS && value.isNotEmpty()) {
            val text = String(value, Charsets.UTF_8).trim('\u0000', ' ', '\r', '\n')
            when (uuid) {
                WatchProtocol.DIS_MODEL_CHAR_UUID -> {
                    _liveState.update { it.copy(disModel = text) }
                    val hwChar = gatt.getService(WatchProtocol.DIS_SERVICE_UUID)
                        ?.getCharacteristic(WatchProtocol.DIS_HW_REV_CHAR_UUID)
                    if (hwChar != null && hasConnectPermission()) {
                        runCatching { gatt.readCharacteristic(hwChar) }
                    }
                }
                WatchProtocol.DIS_HW_REV_CHAR_UUID -> {
                    _liveState.update { it.copy(disHwRev = text) }
                }
            }
        }
    }

    @SuppressLint("MissingPermission")
    private fun markReady(activeGatt: BluetoothGatt) {
        _liveState.update {
            it.copy(
                connectionState = BleConnectionState.CONNECTED,
                mtu = negotiatedMtu,
                lastError = ""
            )
        }
        logConsole("SYS", "NUS ready (MTU=$negotiatedMtu)")
        rssiJob?.cancel()
        rssiJob = scope.launch {
            while (_liveState.value.isConnected) {
                if (hasConnectPermission()) {
                    runCatching { activeGatt.readRemoteRssi() }
                }
                delay(15_000L)
            }
        }
    }

    private fun onRxBytes(bytes: ByteArray) {
        val text = String(bytes, Charsets.UTF_8)
        val completedLines = mutableListOf<String>()
        synchronized(rxLock) {
            for (c in text) {
                if (c == '\n') {
                    if (rxLineBuffer.isNotEmpty()) {
                        completedLines.add(rxLineBuffer.toString())
                        rxLineBuffer.setLength(0)
                    }
                } else if (c != '\r' && rxLineBuffer.length < WatchProtocol.RX_MAX_LINE_BYTES) {
                    rxLineBuffer.append(c)
                }
            }
        }
        for (line in completedLines) {
            logConsole("RX", line)
            val ev = WatchProtocol.parseLine(line)
            applyEventToState(ev)
            _events.tryEmit(ev)
        }
    }

    private fun applyEventToState(ev: WatchEvent) {
        when (ev) {
            is WatchEvent.Version -> _liveState.update {
                it.copy(firmwareVersion = ev.fw, hardwareId = ev.hw)
            }
            is WatchEvent.Status -> _liveState.update {
                it.copy(batteryPct = ev.batteryPct, charging = ev.charging)
            }
            is WatchEvent.Activity -> _liveState.update { cur ->
                cur.copy(
                    lastRealtimeStepsDelta = if (ev.timestampMs == null) ev.stepDelta else cur.lastRealtimeStepsDelta,
                    latestHrm = if (ev.hrm > 0) ev.hrm else cur.latestHrm,
                    actFetchBucketsReceived = if (ev.timestampMs != null) cur.actFetchBucketsReceived + 1 else cur.actFetchBucketsReceived
                )
            }
            is WatchEvent.ActFetchState -> _liveState.update { cur ->
                when (ev.state) {
                    "start" -> cur.copy(actFetchActive = true, actFetchBucketsReceived = 0)
                    "end" -> cur.copy(actFetchActive = false)
                    else -> cur
                }
            }
            is WatchEvent.WatchConfigEvent -> _liveState.update {
                it.copy(
                    config = ev.config,
                    supportsXwExtensions = true,
                    xwVersion = ev.config.xwVersion.ifBlank { it.xwVersion }
                )
            }
            is WatchEvent.WatchAlarmEvent -> _liveState.update { cur ->
                val list = cur.alarms.toMutableList()
                val idx = ev.alarm.index
                if (idx in list.indices) list[idx] = ev.alarm
                cur.copy(alarms = list, supportsXwExtensions = true)
            }
            is WatchEvent.WatchDiagEvent -> _liveState.update {
                it.copy(
                    diag = ev.diag,
                    batteryPct = ev.diag.battPct,
                    charging = ev.diag.charging,
                    supportsXwExtensions = true,
                    xwVersion = ev.diag.xwVersion.ifBlank { it.xwVersion }
                )
            }
            else -> Unit
        }
    }
}
