package com.xiaowatch.companion

import android.app.Application
import com.xiaowatch.companion.ble.BleWatchManager
import com.xiaowatch.companion.data.AppPreferences
import com.xiaowatch.companion.data.UserPrefs
import com.xiaowatch.companion.data.WeatherRepository
import com.xiaowatch.companion.data.XiaoWatchDatabase
import com.xiaowatch.companion.ota.AppUpdateController
import com.xiaowatch.companion.ota.FirmwareUpdateRepository
import com.xiaowatch.companion.ota.OtaUpdateController
import com.xiaowatch.companion.ota.UpdateCheckWorker
import com.xiaowatch.companion.ota.UpdateNotificationManager
import com.xiaowatch.companion.service.CalendarSyncManager
import com.xiaowatch.companion.service.UpcomingCalendarEvent
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch

class AppContainer(app: Application) {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)

    val prefs = AppPreferences(app)
    val db = XiaoWatchDatabase.getInstance(app)
    val ble = BleWatchManager(app)
    val weather = WeatherRepository(app)
    val calendar = CalendarSyncManager(app)
    val firmwareRepo = FirmwareUpdateRepository(app)
    val ota = OtaUpdateController(app, firmwareRepo, ble, prefs)
    val appUpdate = AppUpdateController(app, firmwareRepo, prefs)

    @Volatile
    var cachedPrefs: UserPrefs = UserPrefs()
        private set

    private val _upcomingEvents = MutableStateFlow<List<UpcomingCalendarEvent>>(emptyList())
    val upcomingEvents: StateFlow<List<UpcomingCalendarEvent>> = _upcomingEvents.asStateFlow()

    init {
        scope.launch {
            prefs.prefsFlow.collect { cachedPrefs = it }
        }
        scope.launch {
            var lastSavedVer = ""
            ble.liveState.collect { st ->
                val ver = st.xwVersion.trim()
                if (ver.isNotBlank() && ver != lastSavedVer) {
                    lastSavedVer = ver
                    prefs.setLastKnownWatchVersion(ver)
                }
            }
        }
    }

    fun updateUpcomingEvents(events: List<UpcomingCalendarEvent>) {
        _upcomingEvents.value = events
    }
}

class XiaoWatchApp : Application() {
    lateinit var container: AppContainer
        private set

    override fun onCreate() {
        super.onCreate()
        container = AppContainer(this)
        UpdateNotificationManager.ensureChannel(this)
        UpdateCheckWorker.schedule(this)
    }
}
