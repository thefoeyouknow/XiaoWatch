package com.xiaowatch.companion.data

import android.content.Context
import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.Preferences
import androidx.datastore.preferences.core.booleanPreferencesKey
import androidx.datastore.preferences.core.doublePreferencesKey
import androidx.datastore.preferences.core.edit
import androidx.datastore.preferences.core.intPreferencesKey
import androidx.datastore.preferences.core.stringPreferencesKey
import androidx.datastore.preferences.core.stringSetPreferencesKey
import androidx.datastore.preferences.preferencesDataStore
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.map

private val Context.dataStore: DataStore<Preferences> by preferencesDataStore(name = "xiaowatch_prefs")

data class CachedWeather(
    val tempK: Int = 0,
    val hiK: Int = 0,
    val loK: Int = 0,
    val hum: Int = 0,
    val rain: Int = 0,
    val windKph: Int = 0,
    val owmCode: Int = 800,
    val condition: String = "",
    val location: String = "",
    val updatedAtMs: Long = 0L
) {
    val isValid: Boolean get() = tempK > 150
}

data class UserPrefs(
    val pairedMac: String = "",
    val pairedName: String = "",
    val autoReconnect: Boolean = true,
    val allowAllApps: Boolean = true,
    val allowedPackages: Set<String> = emptySet(),
    val weatherUseGps: Boolean = true,
    val weatherCity: String = "",
    val weatherLat: Double = 0.0,
    val weatherLon: Double = 0.0,
    val useMetric: Boolean = false,
    val selectedCalendarIds: Set<String> = emptySet(),
    val calendarSyncAll: Boolean = true,
    val callAlertsEnabled: Boolean = true,
    val mediaBridgeEnabled: Boolean = true,
    val updateNotificationsEnabled: Boolean = true,
    val lastKnownWatchVersion: String = "",
    val lastNotifiedAppVersion: String = "",
    val lastNotifiedFwVersion: String = "",
    val dailyStepGoal: Int = 8000,
    val lastWeather: CachedWeather = CachedWeather()
)

class AppPreferences(private val context: Context) {

    private object Keys {
        val PAIRED_MAC = stringPreferencesKey("paired_mac")
        val PAIRED_NAME = stringPreferencesKey("paired_name")
        val AUTO_RECONNECT = booleanPreferencesKey("auto_reconnect")
        val ALLOW_ALL_APPS = booleanPreferencesKey("allow_all_apps")
        val ALLOWED_PACKAGES = stringSetPreferencesKey("allowed_packages")
        val WEATHER_USE_GPS = booleanPreferencesKey("weather_use_gps")
        val WEATHER_CITY = stringPreferencesKey("weather_city")
        val WEATHER_LAT = doublePreferencesKey("weather_lat")
        val WEATHER_LON = doublePreferencesKey("weather_lon")
        val USE_METRIC = booleanPreferencesKey("use_metric")
        val SELECTED_CAL_IDS = stringSetPreferencesKey("selected_cal_ids")
        val CAL_SYNC_ALL = booleanPreferencesKey("cal_sync_all")
        val CALL_ALERTS = booleanPreferencesKey("call_alerts")
        val MEDIA_BRIDGE = booleanPreferencesKey("media_bridge")
        val UPDATE_NOTIFS = booleanPreferencesKey("update_notifs")
        val LAST_KNOWN_WATCH_VER = stringPreferencesKey("last_known_watch_ver")
        val LAST_NOTIFIED_APP_VER = stringPreferencesKey("last_notified_app_ver")
        val LAST_NOTIFIED_FW_VER = stringPreferencesKey("last_notified_fw_ver")
        val STEP_GOAL = intPreferencesKey("step_goal")

        val W_TEMP_K = intPreferencesKey("w_temp_k")
        val W_HI_K = intPreferencesKey("w_hi_k")
        val W_LO_K = intPreferencesKey("w_lo_k")
        val W_HUM = intPreferencesKey("w_hum")
        val W_RAIN = intPreferencesKey("w_rain")
        val W_WIND = intPreferencesKey("w_wind")
        val W_CODE = intPreferencesKey("w_code")
        val W_COND = stringPreferencesKey("w_cond")
        val W_LOC = stringPreferencesKey("w_loc")
        val W_TS = stringPreferencesKey("w_ts")
    }

    val prefsFlow: Flow<UserPrefs> = context.dataStore.data.map { p ->
        UserPrefs(
            pairedMac = p[Keys.PAIRED_MAC] ?: "",
            pairedName = p[Keys.PAIRED_NAME] ?: "",
            autoReconnect = p[Keys.AUTO_RECONNECT] ?: true,
            allowAllApps = p[Keys.ALLOW_ALL_APPS] ?: true,
            allowedPackages = p[Keys.ALLOWED_PACKAGES] ?: emptySet(),
            weatherUseGps = p[Keys.WEATHER_USE_GPS] ?: true,
            weatherCity = p[Keys.WEATHER_CITY] ?: "",
            weatherLat = p[Keys.WEATHER_LAT] ?: 0.0,
            weatherLon = p[Keys.WEATHER_LON] ?: 0.0,
            useMetric = p[Keys.USE_METRIC] ?: false,
            selectedCalendarIds = p[Keys.SELECTED_CAL_IDS] ?: emptySet(),
            calendarSyncAll = p[Keys.CAL_SYNC_ALL] ?: true,
            callAlertsEnabled = p[Keys.CALL_ALERTS] ?: true,
            mediaBridgeEnabled = p[Keys.MEDIA_BRIDGE] ?: true,
            updateNotificationsEnabled = p[Keys.UPDATE_NOTIFS] ?: true,
            lastKnownWatchVersion = p[Keys.LAST_KNOWN_WATCH_VER] ?: "",
            lastNotifiedAppVersion = p[Keys.LAST_NOTIFIED_APP_VER] ?: "",
            lastNotifiedFwVersion = p[Keys.LAST_NOTIFIED_FW_VER] ?: "",
            dailyStepGoal = p[Keys.STEP_GOAL] ?: 8000,
            lastWeather = CachedWeather(
                tempK = p[Keys.W_TEMP_K] ?: 0,
                hiK = p[Keys.W_HI_K] ?: 0,
                loK = p[Keys.W_LO_K] ?: 0,
                hum = p[Keys.W_HUM] ?: 0,
                rain = p[Keys.W_RAIN] ?: 0,
                windKph = p[Keys.W_WIND] ?: 0,
                owmCode = p[Keys.W_CODE] ?: 800,
                condition = p[Keys.W_COND] ?: "",
                location = p[Keys.W_LOC] ?: "",
                updatedAtMs = p[Keys.W_TS]?.toLongOrNull() ?: 0L
            )
        )
    }

    suspend fun setPairedDevice(mac: String, name: String) {
        context.dataStore.edit {
            it[Keys.PAIRED_MAC] = mac
            it[Keys.PAIRED_NAME] = name
        }
    }

    suspend fun clearPairedDevice() {
        context.dataStore.edit {
            it[Keys.PAIRED_MAC] = ""
            it[Keys.PAIRED_NAME] = ""
        }
    }

    suspend fun setAutoReconnect(enabled: Boolean) {
        context.dataStore.edit { it[Keys.AUTO_RECONNECT] = enabled }
    }

    suspend fun setAllowAllApps(allowAll: Boolean) {
        context.dataStore.edit { it[Keys.ALLOW_ALL_APPS] = allowAll }
    }

    suspend fun setPackageAllowed(pkg: String, allowed: Boolean) {
        context.dataStore.edit { p ->
            val current = (p[Keys.ALLOWED_PACKAGES] ?: emptySet()).toMutableSet()
            if (allowed) current.add(pkg) else current.remove(pkg)
            p[Keys.ALLOWED_PACKAGES] = current
        }
    }

    suspend fun setWeatherUseGps(useGps: Boolean) {
        context.dataStore.edit { it[Keys.WEATHER_USE_GPS] = useGps }
    }

    suspend fun setManualWeatherCity(city: String, lat: Double, lon: Double) {
        context.dataStore.edit {
            it[Keys.WEATHER_USE_GPS] = false
            it[Keys.WEATHER_CITY] = city
            it[Keys.WEATHER_LAT] = lat
            it[Keys.WEATHER_LON] = lon
        }
    }

    suspend fun setUseMetric(metric: Boolean) {
        context.dataStore.edit { it[Keys.USE_METRIC] = metric }
    }

    suspend fun setCalendarSyncAll(all: Boolean) {
        context.dataStore.edit { it[Keys.CAL_SYNC_ALL] = all }
    }

    suspend fun setCalendarSelected(calId: String, selected: Boolean) {
        context.dataStore.edit { p ->
            val cur = (p[Keys.SELECTED_CAL_IDS] ?: emptySet()).toMutableSet()
            if (selected) cur.add(calId) else cur.remove(calId)
            p[Keys.SELECTED_CAL_IDS] = cur
            p[Keys.CAL_SYNC_ALL] = false
        }
    }

    suspend fun setCallAlertsEnabled(enabled: Boolean) {
        context.dataStore.edit { it[Keys.CALL_ALERTS] = enabled }
    }

    suspend fun setMediaBridgeEnabled(enabled: Boolean) {
        context.dataStore.edit { it[Keys.MEDIA_BRIDGE] = enabled }
    }

    suspend fun setUpdateNotificationsEnabled(enabled: Boolean) {
        context.dataStore.edit { it[Keys.UPDATE_NOTIFS] = enabled }
    }

    suspend fun setLastKnownWatchVersion(version: String) {
        val clean = version.trim()
        if (clean.isNotBlank()) {
            context.dataStore.edit { it[Keys.LAST_KNOWN_WATCH_VER] = clean }
        }
    }

    suspend fun setLastNotifiedAppVersion(version: String) {
        context.dataStore.edit { it[Keys.LAST_NOTIFIED_APP_VER] = version.trim() }
    }

    suspend fun setLastNotifiedFwVersion(version: String) {
        context.dataStore.edit { it[Keys.LAST_NOTIFIED_FW_VER] = version.trim() }
    }

    suspend fun setDailyStepGoal(goal: Int) {
        context.dataStore.edit { it[Keys.STEP_GOAL] = goal.coerceIn(1000, 50000) }
    }

    suspend fun saveCachedWeather(w: CachedWeather) {
        context.dataStore.edit {
            it[Keys.W_TEMP_K] = w.tempK
            it[Keys.W_HI_K] = w.hiK
            it[Keys.W_LO_K] = w.loK
            it[Keys.W_HUM] = w.hum
            it[Keys.W_RAIN] = w.rain
            it[Keys.W_WIND] = w.windKph
            it[Keys.W_CODE] = w.owmCode
            it[Keys.W_COND] = w.condition
            it[Keys.W_LOC] = w.location
            it[Keys.W_TS] = w.updatedAtMs.toString()
        }
    }
}
