package com.xiaowatch.companion.data

import android.Manifest
import android.annotation.SuppressLint
import android.content.Context
import android.content.pm.PackageManager
import android.location.Geocoder
import android.location.Location
import android.location.LocationManager
import android.os.Build
import androidx.core.content.ContextCompat
import com.xiaowatch.companion.protocol.WatchProtocol
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.json.JSONObject
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLEncoder
import java.util.Locale
import kotlin.math.roundToInt

data class CitySearchResult(
    val name: String,
    val region: String,
    val country: String,
    val latitude: Double,
    val longitude: Double
) {
    val displayLabel: String
        get() = listOf(name, region, country).filter { it.isNotBlank() }.joinToString(", ")
}

class WeatherRepository(private val context: Context) {

    suspend fun searchCities(query: String): Result<List<CitySearchResult>> =
        withContext(Dispatchers.IO) {
            runCatching {
                val trimmed = query.trim()
                if (trimmed.length < 2) return@runCatching emptyList()
                val encoded = URLEncoder.encode(trimmed, "UTF-8")
                val url = "https://geocoding-api.open-meteo.com/v1/search?name=$encoded&count=5&language=en&format=json"
                val json = JSONObject(httpGet(url))
                val results = json.optJSONArray("results") ?: return@runCatching emptyList()
                buildList {
                    for (i in 0 until results.length()) {
                        val item = results.getJSONObject(i)
                        add(
                            CitySearchResult(
                                name = item.optString("name", ""),
                                region = item.optString("admin1", ""),
                                country = item.optString("country_code", ""),
                                latitude = item.getDouble("latitude"),
                                longitude = item.getDouble("longitude")
                            )
                        )
                    }
                }
            }
        }

    suspend fun fetchWeather(prefs: UserPrefs): Result<CachedWeather> =
        withContext(Dispatchers.IO) {
            runCatching {
                val (lat, lon, cityLabel) = resolveCoordinates(prefs)
                    ?: error("No location available. Grant Location permission or pick a city in Controls.")

                val latStr = String.format(Locale.US, "%.4f", lat)
                val lonStr = String.format(Locale.US, "%.4f", lon)
                val url = "https://api.open-meteo.com/v1/forecast" +
                    "?latitude=$latStr&longitude=$lonStr" +
                    "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m" +
                    "&daily=temperature_2m_max,temperature_2m_min,precipitation_probability_max" +
                    "&forecast_days=1&timezone=auto"

                val root = JSONObject(httpGet(url))
                val cur = root.getJSONObject("current")
                val daily = root.getJSONObject("daily")

                val tempC = cur.getDouble("temperature_2m")
                val hiC = daily.getJSONArray("temperature_2m_max").optDouble(0, tempC)
                val loC = daily.getJSONArray("temperature_2m_min").optDouble(0, tempC)
                val hum = cur.optDouble("relative_humidity_2m", 0.0).roundToInt().coerceIn(0, 100)
                val windKph = cur.optDouble("wind_speed_10m", 0.0).roundToInt().coerceAtLeast(0)
                val wmoCode = cur.optInt("weather_code", 0)
                val rainArr = daily.optJSONArray("precipitation_probability_max")
                val rain = if (rainArr != null && !rainArr.isNull(0)) rainArr.optInt(0, 0) else 0

                val (owmCode, label) = WatchProtocol.wmoToOwmCode(wmoCode)

                CachedWeather(
                    tempK = (tempC + 273.15).roundToInt(),
                    hiK = (hiC + 273.15).roundToInt(),
                    loK = (loC + 273.15).roundToInt(),
                    hum = hum,
                    rain = rain.coerceIn(0, 100),
                    windKph = windKph,
                    owmCode = owmCode,
                    condition = label,
                    location = cityLabel,
                    updatedAtMs = System.currentTimeMillis()
                )
            }
        }

    private fun resolveCoordinates(prefs: UserPrefs): Triple<Double, Double, String>? {
        if (!prefs.weatherUseGps && (prefs.weatherLat != 0.0 || prefs.weatherLon != 0.0)) {
            return Triple(prefs.weatherLat, prefs.weatherLon, prefs.weatherCity.ifBlank { "Custom" })
        }
        val loc = getLastKnownLocation()
        if (loc != null) {
            val label = reverseGeocodeCity(loc.latitude, loc.longitude)
            return Triple(loc.latitude, loc.longitude, label)
        }
        // Fallback to manual city if GPS is unavailable
        if (prefs.weatherLat != 0.0 || prefs.weatherLon != 0.0) {
            return Triple(prefs.weatherLat, prefs.weatherLon, prefs.weatherCity.ifBlank { "Custom" })
        }
        return null
    }

    @SuppressLint("MissingPermission")
    private fun getLastKnownLocation(): Location? {
        val hasCoarse = ContextCompat.checkSelfPermission(
            context, Manifest.permission.ACCESS_COARSE_LOCATION
        ) == PackageManager.PERMISSION_GRANTED
        if (!hasCoarse) return null

        val lm = context.getSystemService(Context.LOCATION_SERVICE) as? LocationManager ?: return null
        val providers = listOf(
            LocationManager.NETWORK_PROVIDER,
            LocationManager.PASSIVE_PROVIDER,
            LocationManager.GPS_PROVIDER
        )
        return providers.mapNotNull { p ->
            runCatching { lm.getLastKnownLocation(p) }.getOrNull()
        }.maxByOrNull { it.time }
    }

    @Suppress("DEPRECATION")
    private fun reverseGeocodeCity(lat: Double, lon: Double): String =
        runCatching {
            val geocoder = Geocoder(context, Locale.getDefault())
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                // Avoid callback deadlock; simple synchronous call on IO thread when supported
                val list = geocoder.getFromLocation(lat, lon, 1)
                list?.firstOrNull()?.let { it.locality ?: it.subAdminArea ?: it.adminArea }
                    ?: String.format(Locale.US, "%.2f,%.2f", lat, lon)
            } else {
                val list = geocoder.getFromLocation(lat, lon, 1)
                list?.firstOrNull()?.let { it.locality ?: it.subAdminArea ?: it.adminArea }
                    ?: String.format(Locale.US, "%.2f,%.2f", lat, lon)
            }
        }.getOrElse {
            String.format(Locale.US, "%.2f,%.2f", lat, lon)
        }

    private fun httpGet(urlStr: String): String {
        val conn = (URL(urlStr).openConnection() as HttpURLConnection).apply {
            requestMethod = "GET"
            connectTimeout = 10_000
            readTimeout = 10_000
            setRequestProperty("User-Agent", "XiaoWatchCompanion/1.0")
        }
        try {
            val code = conn.responseCode
            if (code !in 200..299) {
                error("HTTP $code from weather service")
            }
            return conn.inputStream.bufferedReader().use { it.readText() }
        } finally {
            conn.disconnect()
        }
    }
}
