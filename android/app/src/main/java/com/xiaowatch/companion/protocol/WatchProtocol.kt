package com.xiaowatch.companion.protocol

import org.json.JSONObject
import java.util.Locale
import java.util.UUID

/**
 * Gadgetbridge / Bangle.js-compatible BLE NUS protocol codec matching
 * zephyr/src/ble/gadgetbridge.c verbatim, plus backward-compatible xw_* extensions.
 */
object WatchProtocol {
    val NUS_SERVICE_UUID: UUID = UUID.fromString("6e400001-b5a3-f393-e0a9-e50e24dcca9e")
    val NUS_RX_CHAR_UUID: UUID = UUID.fromString("6e400002-b5a3-f393-e0a9-e50e24dcca9e") // Phone -> Watch (Write)
    val NUS_TX_CHAR_UUID: UUID = UUID.fromString("6e400003-b5a3-f393-e0a9-e50e24dcca9e") // Watch -> Phone (Notify)
    val CCCD_UUID: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")
    val LEGACY_DFU_SERVICE_UUID: UUID = UUID.fromString("00001530-1212-efde-1523-785feabcd123")
    val LEGACY_DFU_PACKET_CHAR_UUID: UUID = UUID.fromString("00001532-1212-efde-1523-785feabcd123")
    val SECURE_DFU_SERVICE_UUID: UUID = UUID.fromString("0000fe59-0000-1000-8000-00805f9b34fb")
    val DIS_SERVICE_UUID: UUID = UUID.fromString("0000180a-0000-1000-8000-00805f9b34fb")
    val DIS_MODEL_CHAR_UUID: UUID = UUID.fromString("00002a24-0000-1000-8000-00805f9b34fb")
    val DIS_FW_REV_CHAR_UUID: UUID = UUID.fromString("00002a26-0000-1000-8000-00805f9b34fb")
    val DIS_HW_REV_CHAR_UUID: UUID = UUID.fromString("00002a27-0000-1000-8000-00805f9b34fb")
    val MCUMGR_SMP_SERVICE_UUID: UUID = UUID.fromString("8d53dc1d-1db7-4cd3-868b-8a527460aa84")

    const val DEFAULT_DEVICE_NAME = "Bangle.js XiaoWatch"
    const val MAX_CAL_EVENTS = 16
    const val RX_MAX_LINE_BYTES = 1000

    /**
     * Strip emojis and non-printable/non-ASCII characters that LVGL Montserrat fonts lack,
     * collapsing excessive whitespace cleanly.
     */
    fun sanitizeAscii(input: String, maxLen: Int): String {
        val sb = StringBuilder(minOf(input.length, maxLen))
        var lastWasSpace = false
        for (ch in input) {
            when {
                ch == '\n' || ch == '\r' || ch == '\t' || ch == ' ' -> {
                    if (!lastWasSpace && sb.isNotEmpty()) {
                        sb.append(' ')
                        lastWasSpace = true
                    }
                }
                ch in '\u2018'..'\u201B' -> { sb.append('\''); lastWasSpace = false }
                ch in '\u201C'..'\u201F' -> { sb.append('"'); lastWasSpace = false }
                ch == '\u2013' || ch == '\u2014' -> { sb.append('-'); lastWasSpace = false }
                ch == '\u2026' -> {
                    if (sb.length + 3 <= maxLen) sb.append("...")
                    lastWasSpace = false
                }
                ch.code in 0x20..0x7E -> {
                    sb.append(ch)
                    lastWasSpace = false
                }
                // Drop emojis / combining marks / unsupported glyphs
            }
            if (sb.length >= maxLen) break
        }
        return sb.toString().trim()
    }

    /**
     * Escape a string as a JSON literal body (without surrounding quotes), matching
     * gadgetbridge.c's get_json_str() parser.
     */
    fun escapeJson(input: String): String {
        val sb = StringBuilder(input.length + 4)
        for (c in input) {
            when (c) {
                '\\' -> sb.append("\\\\")
                '"' -> sb.append("\\\"")
                '\n' -> sb.append("\\n")
                '\r' -> sb.append(" ")
                '\t' -> sb.append("\\t")
                else -> if (c.code >= 0x20) sb.append(c)
            }
        }
        return sb.toString()
    }

    // -------------------------------------------------------------------------
    // Phone -> Watch TX Builders
    // -------------------------------------------------------------------------

    /**
     * Sync UTC epoch seconds and timezone offset in minutes (e.g. -300 -> "-5.0", -330 -> "-5.5").
     * Always uses Locale.US decimal point so firmware parse_tz_minutes() never breaks.
     */
    fun buildSetTime(epochSec: Long, tzOffsetMinutes: Int): String {
        val tzHours = tzOffsetMinutes / 60.0
        val tzStr = String.format(Locale.US, "%.2f", tzHours)
            .trimEnd('0')
            .let { if (it.endsWith(".")) "${it}0" else it }
        return "\u0010setTime($epochSec);E.setTimeZone($tzStr)\n"
    }

    fun buildNotify(id: Long, src: String, title: String, body: String): String {
        val s = escapeJson(sanitizeAscii(src, 48))
        val t = escapeJson(sanitizeAscii(title, 56))
        val b = escapeJson(sanitizeAscii(body, 118))
        return """{"t":"notify","id":$id,"src":"$s","title":"$t","body":"$b"}""" + "\n"
    }

    fun buildNotifyUpdate(id: Long, title: String?, body: String?): String {
        val sb = StringBuilder("""{"t":"notify~","id":$id""")
        if (!title.isNullOrBlank()) {
            sb.append(""","title":"${escapeJson(sanitizeAscii(title, 56))}"""")
        }
        if (!body.isNullOrBlank()) {
            sb.append(""","body":"${escapeJson(sanitizeAscii(body, 118))}"""")
        }
        sb.append("}\n")
        return sb.toString()
    }

    fun buildNotifyRemove(id: Long): String =
        """{"t":"notify-","id":$id}""" + "\n"

    fun buildWeather(
        tempK: Int,
        hiK: Int,
        loK: Int,
        hum: Int,
        rain: Int,
        windKph: Int,
        owmCode: Int,
        txt: String,
        loc: String
    ): String {
        val safeTxt = escapeJson(sanitizeAscii(txt, 26))
        val safeLoc = escapeJson(sanitizeAscii(loc, 22))
        val clampedHum = hum.coerceIn(0, 100)
        val clampedRain = rain.coerceIn(0, 100)
        val clampedWind = windKph.coerceAtLeast(0)
        return """{"t":"weather","temp":$tempK,"hi":$hiK,"lo":$loK,"hum":$clampedHum,"rain":$clampedRain,"wind":$clampedWind,"code":$owmCode,"txt":"$safeTxt","loc":"$safeLoc"}""" + "\n"
    }

    /**
     * Map Open-Meteo WMO weather interpretation code (0..99) to OpenWeatherMap code (200..804)
     * plus short watch-friendly label.
     */
    fun wmoToOwmCode(wmoCode: Int): Pair<Int, String> = when (wmoCode) {
        0 -> 800 to "Clear"
        1 -> 801 to "Mostly Clear"
        2 -> 802 to "Partly Cloudy"
        3 -> 804 to "Overcast"
        45, 48 -> 741 to "Fog"
        51, 53, 55 -> 300 to "Drizzle"
        56, 57 -> 311 to "Freezing Drizzle"
        61 -> 500 to "Light Rain"
        63 -> 501 to "Rain"
        65 -> 502 to "Heavy Rain"
        66, 67 -> 511 to "Freezing Rain"
        71 -> 600 to "Light Snow"
        73 -> 601 to "Snow"
        75 -> 602 to "Heavy Snow"
        77 -> 611 to "Snow Grains"
        80, 81 -> 521 to "Showers"
        82 -> 522 to "Heavy Showers"
        85, 86 -> 621 to "Snow Showers"
        95 -> 211 to "Thunderstorm"
        96, 99 -> 202 to "Severe Storm"
        else -> 800 to "Clear"
    }

    fun buildMusicInfo(artist: String, track: String): String {
        val a = escapeJson(sanitizeAscii(artist, 34))
        val tr = escapeJson(sanitizeAscii(track, 38))
        return """{"t":"musicinfo","artist":"$a","track":"$tr"}""" + "\n"
    }

    fun buildMusicState(playing: Boolean): String =
        """{"t":"musicstate","state":"${if (playing) "play" else "pause"}"}""" + "\n"

    fun buildCall(cmd: String, name: String = "", number: String = ""): String {
        val n = escapeJson(sanitizeAscii(name, 34))
        val num = escapeJson(sanitizeAscii(number, 22))
        return if (n.isEmpty() && num.isEmpty()) {
            """{"t":"call","cmd":"${escapeJson(cmd)}"}""" + "\n"
        } else {
            """{"t":"call","cmd":"${escapeJson(cmd)}","name":"$n","number":"$num"}""" + "\n"
        }
    }

    /**
     * For allDay == true, timestampSec MUST be 00:00:00 UTC of the event calendar date to match
     * zephyr/src/ble/gadgetbridge.c (which keeps all-day events in UTC and only shifts timed events).
     */
    fun buildCalendarEvent(
        id: Long,
        timestampSec: Long,
        durationSec: Long,
        allDay: Boolean,
        title: String,
        location: String
    ): String {
        val t = escapeJson(sanitizeAscii(title, 34))
        val l = escapeJson(sanitizeAscii(location, 26))
        val dur = durationSec.coerceAtLeast(0L)
        return """{"t":"calendar","id":$id,"timestamp":$timestampSec,"durationInSeconds":$dur,"allDay":$allDay,"title":"$t","location":"$l"}""" + "\n"
    }

    fun buildCalendarDelete(id: Long): String =
        """{"t":"calendar-","id":$id}""" + "\n"

    fun buildFindWatch(ring: Boolean): String =
        """{"t":"find","n":$ring}""" + "\n"

    fun buildActFetch(sinceEpochSec: Long): String =
        """{"t":"actfetch","ts":${sinceEpochSec.coerceAtLeast(0L)}}""" + "\n"

    // Native XiaoWatch extensions (strictly opt-in; zero impact on Gadgetbridge)
    fun buildCfgGet(): String = """{"t":"xw_cfg_get"}""" + "\n"

    fun buildCfgSet(patch: WatchConfigPatch): String {
        val sb = StringBuilder("""{"t":"xw_cfg_set"""")
        patch.watchFace?.let { sb.append(""","face":$it""") }
        patch.accentTheme?.let { sb.append(""","accent":$it""") }
        patch.nightRedMode?.let { sb.append(""","night_red":$it""") }
        patch.dualTzOffsetH?.let { sb.append(""","dual_tz":$it""") }
        patch.brightnessPct?.let { sb.append(""","bri":$it""") }
        patch.sleepTimeoutSec?.let { sb.append(""","to":$it""") }
        patch.timeFormat12h?.let { sb.append(""","h12":${if (it) 1 else 0}""") }
        patch.wristWakeEn?.let { sb.append(""","wrist":${if (it) 1 else 0}""") }
        patch.alertMode?.let { sb.append(""","alert":$it""") }
        patch.stepGoal?.let { sb.append(""","goal":$it""") }
        patch.deskMode?.let { sb.append(""","desk":$it""") }
        sb.append("}\n")
        return sb.toString()
    }

    fun buildAlarmGet(): String = """{"t":"xw_alarm_get"}""" + "\n"

    fun buildAlarmSet(alarm: WatchAlarm): String =
        """{"t":"xw_alarm_set","i":${alarm.index},"h":${alarm.hour.coerceIn(0, 23)},"m":${alarm.minute.coerceIn(0, 59)},"en":${if (alarm.enabled) 1 else 0},"rep":${if (alarm.repeatDaily) 1 else 0}}""" + "\n"

    fun buildDiagGet(): String = """{"t":"xw_diag_get"}""" + "\n"

    fun buildEnterOta(): String = """{"t":"xw_ota"}""" + "\n"

    // -------------------------------------------------------------------------
    // Watch -> Phone RX Parser
    // -------------------------------------------------------------------------

    fun parseLine(rawLine: String): WatchEvent {
        // Watch firmware intentionally appends a trailing space before \n for Gadgetbridge.
        val line = rawLine.trim().trimStart('\u0010', '\u0003')
        if (line.isEmpty() || !line.startsWith("{")) {
            return WatchEvent.RawLine(rawLine.trimEnd('\r', '\n'))
        }
        return try {
            val json = JSONObject(line)
            when (val t = json.optString("t", "")) {
                "ver" -> WatchEvent.Version(
                    fw = json.optString("fw", ""),
                    hw = json.optString("hw", "")
                )
                "status" -> WatchEvent.Status(
                    batteryPct = json.optInt("bat", -1).coerceIn(0, 100),
                    charging = json.optInt("chg", 0) != 0 || json.optBoolean("chg", false)
                )
                "act" -> {
                    val ts = if (json.has("ts")) json.optLong("ts", 0L) else null
                    WatchEvent.Activity(
                        timestampMs = ts,
                        stepDelta = json.optInt("stp", 0).coerceAtLeast(0),
                        hrm = json.optInt("hrm", 0).coerceAtLeast(0),
                        realtime = json.optInt("rt", 0) != 0
                    )
                }
                "actfetch" -> WatchEvent.ActFetchState(
                    state = json.optString("state", "")
                )
                "music" -> WatchEvent.MusicCommand(
                    cmd = json.optString("n", "")
                )
                "notify" -> WatchEvent.NotifyAction(
                    id = json.optLong("id", 0L),
                    action = json.optString("n", "")
                )
                "findPhone" -> WatchEvent.FindPhone(
                    ring = json.optBoolean("n", false)
                )
                "call" -> WatchEvent.CallAction(
                    action = json.optString("n", "")
                )
                "force_calendar_sync" -> WatchEvent.ForceCalendarSync
                "xw_cfg" -> WatchEvent.WatchConfigEvent(
                    WatchConfig(
                        watchFace = json.optInt("face", 0),
                        accentTheme = json.optInt("accent", 0),
                        nightRedMode = json.optInt("night_red", 0),
                        dualTzOffsetH = json.optInt("dual_tz", 0),
                        brightnessPct = json.optInt("bri", 75),
                        sleepTimeoutSec = json.optInt("to", 10),
                        timeFormat12h = json.optInt("h12", 1) != 0,
                        wristWakeEn = json.optInt("wrist", 1) != 0,
                        alertMode = json.optInt("alert", 0),
                        stepGoal = json.optInt("goal", 8000),
                        slotMode = json.optInt("slot", 0),
                        xwVersion = json.optString("ver", ""),
                        deskMode = json.optInt("desk", 1).coerceIn(0, 2),
                        boardId = json.optString("board", ""),
                        otaTransport = json.optString("ota", "")
                    )
                )
                "xw_alm" -> WatchEvent.WatchAlarmEvent(
                    WatchAlarm(
                        index = json.optInt("i", 0).coerceIn(0, 2),
                        hour = json.optInt("h", 7).coerceIn(0, 23),
                        minute = json.optInt("m", 0).coerceIn(0, 59),
                        enabled = json.optInt("en", 0) != 0,
                        repeatDaily = json.optInt("rep", 1) != 0
                    )
                )
                "xw_diag" -> WatchEvent.WatchDiagEvent(
                    WatchDiag(
                        battMv = json.optInt("mv", 0),
                        battPct = json.optInt("bat", 0),
                        charging = json.optInt("chg", 0) != 0,
                        steps = json.optInt("stp", 0),
                        imuOk = json.optInt("imu_ok", 0) != 0,
                        sleepEnterMv = json.optInt("slp_mv", 0),
                        lastSleepSec = json.optLong("slp_last", 0L),
                        totalSleepSec = json.optLong("slp_tot", 0L),
                        wakesTouch = json.optLong("wk_t", 0L),
                        wakesImu = json.optLong("wk_i", 0L),
                        wakesBle = json.optLong("wk_b", 0L),
                        imuFiltered = json.optLong("imu_flt", 0L),
                        xwVersion = json.optString("ver", ""),
                        boardId = json.optString("board", ""),
                        otaTransport = json.optString("ota", "")
                    )
                )
                "xw_ota_ack" -> WatchEvent.OtaAck
                else -> WatchEvent.RawLine(line)
            }
        } catch (_: Exception) {
            WatchEvent.RawLine(line)
        }
    }
}

data class WatchConfig(
    val watchFace: Int = 0,         // 0=Pilot, 1=Digital, 2=Orbital
    val accentTheme: Int = 0,       // 0=Cyan, 1=Amber, 2=Emerald, 3=Crimson, 4=Ice
    val nightRedMode: Int = 0,      // 0=Off, 1=Auto, 2=On
    val dualTzOffsetH: Int = 0,     // -12..+12
    val brightnessPct: Int = 75,    // 25, 50, 75, 100
    val sleepTimeoutSec: Int = 10,  // 0=Never, 5, 10, 15, 30, 60
    val timeFormat12h: Boolean = true,
    val wristWakeEn: Boolean = true,
    val alertMode: Int = 0,         // 0=Both, 1=Vibe, 2=Mute
    val stepGoal: Int = 8000,
    val slotMode: Int = 0,          // 0=SD+USB, 1=uSonicSD
    val xwVersion: String = "",
    val deskMode: Int = 1,          // 0=Off, 1=Nightstand, 2=Always-On
    val boardId: String = "",       // Optional explicit board target (e.g. "xiao_nrf52840", "xiao_esp32c6")
    val otaTransport: String = ""   // Optional explicit OTA hint (e.g. "dfu", "smp", "esp")
)

data class WatchConfigPatch(
    val watchFace: Int? = null,
    val accentTheme: Int? = null,
    val nightRedMode: Int? = null,
    val dualTzOffsetH: Int? = null,
    val brightnessPct: Int? = null,
    val sleepTimeoutSec: Int? = null,
    val timeFormat12h: Boolean? = null,
    val wristWakeEn: Boolean? = null,
    val alertMode: Int? = null,
    val stepGoal: Int? = null,
    val deskMode: Int? = null
)

data class WatchAlarm(
    val index: Int,
    val hour: Int = 7,
    val minute: Int = 0,
    val enabled: Boolean = false,
    val repeatDaily: Boolean = true
)

data class WatchDiag(
    val battMv: Int = 0,
    val battPct: Int = 0,
    val charging: Boolean = false,
    val steps: Int = 0,
    val imuOk: Boolean = false,
    val sleepEnterMv: Int = 0,
    val lastSleepSec: Long = 0L,
    val totalSleepSec: Long = 0L,
    val wakesTouch: Long = 0L,
    val wakesImu: Long = 0L,
    val wakesBle: Long = 0L,
    val imuFiltered: Long = 0L,
    val xwVersion: String = "",
    val boardId: String = "",
    val otaTransport: String = ""
)

sealed class WatchEvent {
    data class Version(val fw: String, val hw: String) : WatchEvent()
    data class Status(val batteryPct: Int, val charging: Boolean) : WatchEvent()
    data class Activity(
        val timestampMs: Long?,
        val stepDelta: Int,
        val hrm: Int,
        val realtime: Boolean
    ) : WatchEvent()
    data class ActFetchState(val state: String) : WatchEvent()
    data class MusicCommand(val cmd: String) : WatchEvent()
    data class NotifyAction(val id: Long, val action: String) : WatchEvent()
    data class FindPhone(val ring: Boolean) : WatchEvent()
    data class CallAction(val action: String) : WatchEvent()
    data object ForceCalendarSync : WatchEvent()
    data class WatchConfigEvent(val config: WatchConfig) : WatchEvent()
    data class WatchAlarmEvent(val alarm: WatchAlarm) : WatchEvent()
    data class WatchDiagEvent(val diag: WatchDiag) : WatchEvent()
    data object OtaAck : WatchEvent()
    data class RawLine(val line: String) : WatchEvent()
}
