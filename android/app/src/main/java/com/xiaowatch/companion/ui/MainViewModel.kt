package com.xiaowatch.companion.ui

import android.app.Application
import android.content.Intent
import android.content.pm.PackageManager
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.xiaowatch.companion.XiaoWatchApp
import com.xiaowatch.companion.ble.BleConnectionState
import com.xiaowatch.companion.ble.ConsoleEntry
import com.xiaowatch.companion.ble.ScannedWatch
import com.xiaowatch.companion.ble.WatchLiveState
import com.xiaowatch.companion.data.CitySearchResult
import com.xiaowatch.companion.data.DailyStepSum
import com.xiaowatch.companion.data.HeartRateEntity
import com.xiaowatch.companion.data.HourlyStepSum
import com.xiaowatch.companion.data.UserPrefs
import com.xiaowatch.companion.ota.AppUpdateUiState
import com.xiaowatch.companion.ota.GithubReleaseInfo
import com.xiaowatch.companion.ota.OtaUiState
import com.xiaowatch.companion.ota.UpdateNotificationManager
import com.xiaowatch.companion.protocol.WatchAlarm
import com.xiaowatch.companion.protocol.WatchConfigPatch
import com.xiaowatch.companion.protocol.WatchProtocol
import com.xiaowatch.companion.service.DeviceCalendar
import com.xiaowatch.companion.service.UpcomingCalendarEvent
import com.xiaowatch.companion.service.XiaoWatchBleService
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.text.SimpleDateFormat
import java.util.Calendar
import java.util.Date
import java.util.Locale
import java.util.TimeZone

data class InstalledAppItem(
    val packageName: String,
    val label: String
)

class MainViewModel(application: Application) : AndroidViewModel(application) {
    private val app = application as XiaoWatchApp
    private val container = app.container

    private val todayIso: String = SimpleDateFormat("yyyy-MM-dd", Locale.US).format(Date())
    private val weekAgoIso: String = run {
        val cal = Calendar.getInstance()
        cal.add(Calendar.DAY_OF_YEAR, -6)
        SimpleDateFormat("yyyy-MM-dd", Locale.US).format(cal.time)
    }

    val liveState: StateFlow<WatchLiveState> = container.ble.liveState
    val scanResults: StateFlow<List<ScannedWatch>> = container.ble.scanResults
    val console: StateFlow<List<ConsoleEntry>> = container.ble.console
    val upcomingEvents: StateFlow<List<UpcomingCalendarEvent>> = container.upcomingEvents
    val otaState: StateFlow<OtaUiState> = container.ota.state
    val appUpdateState: StateFlow<AppUpdateUiState> = container.appUpdate.state
    private var autoCheckedGithub = false

    val prefs: StateFlow<UserPrefs> = container.prefs.prefsFlow
        .stateIn(viewModelScope, SharingStarted.Eagerly, UserPrefs())

    val todaySteps: StateFlow<Int> = container.db.activityDao().observeDailyTotal(todayIso)
        .stateIn(viewModelScope, SharingStarted.WhileSubscribed(5000), 0)

    val hourlySteps: StateFlow<List<HourlyStepSum>> = container.db.activityDao().observeHourlySteps(todayIso)
        .stateIn(viewModelScope, SharingStarted.WhileSubscribed(5000), emptyList())

    val dailySummaries: StateFlow<List<DailyStepSum>> = container.db.activityDao().observeDailySummaries(weekAgoIso)
        .stateIn(viewModelScope, SharingStarted.WhileSubscribed(5000), emptyList())

    val latestHeartRate: StateFlow<HeartRateEntity?> = container.db.activityDao().observeLatestHeartRate()
        .stateIn(viewModelScope, SharingStarted.WhileSubscribed(5000), null)

    private val _statusBanner = MutableStateFlow("")
    val statusBanner: StateFlow<String> = _statusBanner.asStateFlow()

    private val _cityResults = MutableStateFlow<List<CitySearchResult>>(emptyList())
    val cityResults: StateFlow<List<CitySearchResult>> = _cityResults.asStateFlow()

    private val _deviceCalendars = MutableStateFlow<List<DeviceCalendar>>(emptyList())
    val deviceCalendars: StateFlow<List<DeviceCalendar>> = _deviceCalendars.asStateFlow()

    private val _installedApps = MutableStateFlow<List<InstalledAppItem>>(emptyList())
    val installedApps: StateFlow<List<InstalledAppItem>> = _installedApps.asStateFlow()

    private val _findingWatch = MutableStateFlow(false)
    val findingWatch: StateFlow<Boolean> = _findingWatch.asStateFlow()

    init {
        refreshCalendars()
        loadInstalledApps()
        container.appUpdate.checkForUpdate()
        viewModelScope.launch {
            liveState.collect { st ->
                if (!autoCheckedGithub && st.supportsXwExtensions && st.xwVersion.isNotBlank()) {
                    autoCheckedGithub = true
                    container.ota.checkForUpdate(st.xwVersion)
                }
            }
        }
    }

    private fun flashBanner(msg: String) {
        viewModelScope.launch {
            _statusBanner.value = msg
            delay(3_200L)
            if (_statusBanner.value == msg) _statusBanner.value = ""
        }
    }

    fun startScan() {
        container.ble.startScan()
    }

    fun stopScan() {
        container.ble.stopScan()
    }

    fun pairAndConnect(address: String, name: String) {
        viewModelScope.launch {
            container.prefs.setPairedDevice(address, name)
            XiaoWatchBleService.startIfPermitted(app, address, name)
            flashBanner("Connecting to $name…")
        }
    }

    fun reconnectSaved() {
        viewModelScope.launch {
            val p = container.prefs.prefsFlow.first()
            if (p.pairedMac.isNotBlank()) {
                XiaoWatchBleService.startIfPermitted(app, p.pairedMac, p.pairedName)
            } else {
                container.ble.startScan()
            }
        }
    }

    fun disconnect() {
        XiaoWatchBleService.sendAction(app, XiaoWatchBleService.ACTION_DISCONNECT)
        container.ble.disconnect(clearReconnect = true)
    }

    fun forgetWatch() {
        disconnect()
        viewModelScope.launch {
            container.prefs.clearPairedDevice()
            flashBanner("Watch unpaired")
        }
    }

    fun syncAll() {
        if (!liveState.value.isConnected) {
            flashBanner("Connect watch first")
            return
        }
        XiaoWatchBleService.sendAction(app, XiaoWatchBleService.ACTION_SYNC_ALL)
        flashBanner("Syncing time, steps, weather & calendar…")
    }

    fun toggleFindWatch() {
        if (!liveState.value.isConnected) {
            flashBanner("Connect watch first")
            return
        }
        val next = !_findingWatch.value
        _findingWatch.value = next
        container.ble.sendLine(WatchProtocol.buildFindWatch(next))
        if (next) {
            viewModelScope.launch {
                delay(15_000L)
                _findingWatch.value = false
            }
        }
    }

    fun sendTestNotification() {
        if (!liveState.value.isConnected) {
            flashBanner("Connect watch first")
            return
        }
        val sent = container.ble.sendLine(
            WatchProtocol.buildNotify(
                id = System.currentTimeMillis() / 1000L,
                src = "XiaoWatch",
                title = "Companion Linked",
                body = "Your Pixel 10a is synced and ready!"
            )
        )
        flashBanner(if (sent) "Test notification sent" else "Send failed")
    }

    fun syncTimeOnly() {
        val nowMs = System.currentTimeMillis()
        val tzMin = TimeZone.getDefault().getOffset(nowMs) / 60_000
        if (container.ble.sendLine(WatchProtocol.buildSetTime(nowMs / 1000L, tzMin))) {
            container.ble.markTimeSynced()
            flashBanner("Time & timezone synced")
        }
    }

    fun syncWeatherNow() {
        viewModelScope.launch {
            val p = container.prefs.prefsFlow.first()
            val res = container.weather.fetchWeather(p)
            res.onSuccess { w ->
                container.prefs.saveCachedWeather(w)
                if (liveState.value.isConnected) {
                    container.ble.sendLine(
                        WatchProtocol.buildWeather(
                            w.tempK, w.hiK, w.loK, w.hum, w.rain, w.windKph, w.owmCode, w.condition, w.location
                        )
                    )
                    container.ble.markWeatherSynced()
                }
                flashBanner("Weather updated: ${w.location}")
            }.onFailure { err ->
                flashBanner(err.message ?: "Weather fetch failed")
            }
        }
    }

    fun syncCalendarNow() {
        viewModelScope.launch {
            container.calendar.resetCache()
            val p = container.prefs.prefsFlow.first()
            val (cmds, events) = container.calendar.buildSyncCommands(p)
            container.updateUpcomingEvents(events)
            if (liveState.value.isConnected) {
                cmds.forEach {
                    container.ble.sendLine(it)
                    delay(35L)
                }
                container.ble.markCalendarSynced()
                flashBanner("Synced ${events.size} calendar events")
            } else {
                flashBanner("Loaded ${events.size} local events")
            }
        }
    }

    fun requestActFetch(since24h: Boolean = false) {
        if (!liveState.value.isConnected) {
            flashBanner("Connect watch first")
            return
        }
        viewModelScope.launch {
            val cursor = if (since24h) {
                (System.currentTimeMillis() / 1000L) - 86_400L
            } else {
                container.db.activityDao().getLatestBucketEpochSec()
                    ?: ((System.currentTimeMillis() / 1000L) - 86_400L)
            }
            container.ble.sendLine(WatchProtocol.buildActFetch(cursor))
            flashBanner("Fetching 10-min step history…")
        }
    }

    fun searchCities(query: String) {
        viewModelScope.launch {
            container.weather.searchCities(query)
                .onSuccess { _cityResults.value = it }
                .onFailure { _cityResults.value = emptyList() }
        }
    }

    fun selectManualCity(city: CitySearchResult) {
        viewModelScope.launch {
            container.prefs.setManualWeatherCity(city.displayLabel, city.latitude, city.longitude)
            _cityResults.value = emptyList()
            syncWeatherNow()
        }
    }

    fun setWeatherUseGps(useGps: Boolean) {
        viewModelScope.launch {
            container.prefs.setWeatherUseGps(useGps)
            if (useGps) syncWeatherNow()
        }
    }

    fun setUseMetric(metric: Boolean) {
        viewModelScope.launch { container.prefs.setUseMetric(metric) }
    }

    fun refreshCalendars() {
        viewModelScope.launch {
            _deviceCalendars.value = container.calendar.listDeviceCalendars()
        }
    }

    fun setCalendarSyncAll(all: Boolean) {
        viewModelScope.launch { container.prefs.setCalendarSyncAll(all) }
    }

    fun toggleCalendar(calId: Long, selected: Boolean) {
        viewModelScope.launch { container.prefs.setCalendarSelected(calId.toString(), selected) }
    }

    // Watch Settings & Alarms (native xw_* extensions)
    fun patchWatchConfig(patch: WatchConfigPatch) {
        if (!liveState.value.isConnected) {
            flashBanner("Connect watch to apply setting")
            return
        }
        container.ble.sendLine(WatchProtocol.buildCfgSet(patch))
        patch.stepGoal?.let { g ->
            viewModelScope.launch { container.prefs.setDailyStepGoal(g) }
        }
    }

    fun setWatchAlarm(alarm: WatchAlarm) {
        if (!liveState.value.isConnected) {
            flashBanner("Connect watch to update alarm")
            return
        }
        container.ble.sendLine(WatchProtocol.buildAlarmSet(alarm))
    }

    fun refreshWatchDiagnostics() {
        if (!liveState.value.isConnected) {
            flashBanner("Connect watch first")
            return
        }
        container.ble.sendLine(WatchProtocol.buildDiagGet())
    }

    fun sendRawCommand(text: String) {
        val trimmed = text.trim()
        if (trimmed.isEmpty()) return
        if (!container.ble.sendLine(trimmed)) {
            flashBanner("Not connected")
        }
    }

    fun clearConsole() {
        container.ble.clearConsole()
    }

    fun checkFirmwareUpdate() {
        container.ota.checkForUpdate(liveState.value.xwVersion)
    }

    fun startOtaUpdate(release: GithubReleaseInfo) {
        container.ota.startOtaPush(
            release = release,
            fallbackMac = container.cachedPrefs.pairedMac,
            fallbackName = container.cachedPrefs.pairedName
        )
    }

    fun abortOtaUpdate() {
        container.ota.abortOta()
    }

    fun dismissOtaOverlay() {
        container.ota.dismissOverlay()
    }

    fun showOtaOverlay() {
        container.ota.showOverlay()
    }

    fun checkAppUpdate() {
        container.appUpdate.checkForUpdate()
    }

    fun downloadAndInstallAppUpdate(release: GithubReleaseInfo) {
        container.appUpdate.downloadAndInstall(release)
    }

    fun installDownloadedAppUpdate() {
        container.appUpdate.installDownloadedApk()
    }

    fun openAppInstallSettings() {
        container.appUpdate.openInstallPermissionSettings()
    }

    fun onAppResumed() {
        container.appUpdate.onHostResumed()
    }

    // Alerts & App Filters
    fun setCallAlerts(enabled: Boolean) {
        viewModelScope.launch { container.prefs.setCallAlertsEnabled(enabled) }
    }

    fun setMediaBridge(enabled: Boolean) {
        viewModelScope.launch { container.prefs.setMediaBridgeEnabled(enabled) }
    }

    fun setUpdateNotifications(enabled: Boolean) {
        viewModelScope.launch {
            container.prefs.setUpdateNotificationsEnabled(enabled)
            if (!enabled) {
                UpdateNotificationManager.cancelAll(app)
            }
        }
    }

    fun setAllowAllApps(allowAll: Boolean) {
        viewModelScope.launch { container.prefs.setAllowAllApps(allowAll) }
    }

    fun togglePackageAllowed(pkg: String, allowed: Boolean) {
        viewModelScope.launch { container.prefs.setPackageAllowed(pkg, allowed) }
    }

    fun setDailyStepGoal(goal: Int) {
        viewModelScope.launch {
            container.prefs.setDailyStepGoal(goal)
            if (liveState.value.isConnected && liveState.value.supportsXwExtensions) {
                container.ble.sendLine(WatchProtocol.buildCfgSet(WatchConfigPatch(stepGoal = goal)))
            }
        }
    }

    fun loadInstalledApps() {
        viewModelScope.launch {
            val apps = withContext(Dispatchers.IO) {
                val pm = app.packageManager
                val intent = Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER)
                pm.queryIntentActivities(intent, PackageManager.ResolveInfoFlags.of(0))
                    .mapNotNull { ri ->
                        val pkg = ri.activityInfo?.packageName ?: return@mapNotNull null
                        if (pkg == app.packageName) return@mapNotNull null
                        InstalledAppItem(pkg, ri.loadLabel(pm).toString())
                    }
                    .distinctBy { it.packageName }
                    .sortedBy { it.label.lowercase(Locale.getDefault()) }
            }
            _installedApps.value = apps
        }
    }

    fun connectionLabel(state: BleConnectionState): String = when (state) {
        BleConnectionState.CONNECTED -> "Connected"
        BleConnectionState.CONNECTING -> "Connecting"
        BleConnectionState.DISCOVERING -> "Handshaking"
        BleConnectionState.SCANNING -> "Scanning"
        BleConnectionState.DISCONNECTED -> "Offline"
    }
}
