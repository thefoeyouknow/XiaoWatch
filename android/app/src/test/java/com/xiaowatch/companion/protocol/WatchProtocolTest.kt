package com.xiaowatch.companion.protocol

import com.xiaowatch.companion.ota.FirmwareUpdateRepository
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class WatchProtocolTest {

    @Test
    fun buildSetTime_formatsNegativeAndHalfHourZonesWithDot() {
        val est = WatchProtocol.buildSetTime(1735142400L, -300)
        assertEquals("\u0010setTime(1735142400);E.setTimeZone(-5.0)\n", est)

        val ist = WatchProtocol.buildSetTime(1735142400L, 330)
        assertEquals("\u0010setTime(1735142400);E.setTimeZone(5.5)\n", ist)

        val nst = WatchProtocol.buildSetTime(1735142400L, -210)
        assertEquals("\u0010setTime(1735142400);E.setTimeZone(-3.5)\n", nst)
    }

    @Test
    fun buildNotify_escapesJsonAndStripsEmoji() {
        val raw = WatchProtocol.buildNotify(
            id = 42L,
            src = "Messages \uD83D\uDE00",
            title = "Bob \"Work\"",
            body = "Line1\nLine2\\path — okay\u2026"
        )
        assertTrue(raw.endsWith("\n"))
        val json = JSONObject(raw.trim())
        assertEquals("notify", json.getString("t"))
        assertEquals(42L, json.getLong("id"))
        assertEquals("Messages", json.getString("src"))
        assertEquals("Bob \"Work\"", json.getString("title"))
        assertEquals("Line1 Line2\\path - okay...", json.getString("body"))
    }

    @Test
    fun buildCalendarEvent_preservesUtcAllDayTimestamp() {
        val utcMidnight = 1735084800L // 2024-12-25 00:00:00 UTC
        val line = WatchProtocol.buildCalendarEvent(
            id = 77L,
            timestampSec = utcMidnight,
            durationSec = 86400L,
            allDay = true,
            title = "Christmas Day",
            location = "Home"
        )
        val json = JSONObject(line.trim())
        assertEquals("calendar", json.getString("t"))
        assertEquals(utcMidnight, json.getLong("timestamp"))
        assertTrue(json.getBoolean("allDay"))
        assertEquals("Christmas Day", json.getString("title"))
    }

    @Test
    fun wmoToOwmCode_mapsKeyConditions() {
        assertEquals(800 to "Clear", WatchProtocol.wmoToOwmCode(0))
        assertEquals(501 to "Rain", WatchProtocol.wmoToOwmCode(63))
        assertEquals(601 to "Snow", WatchProtocol.wmoToOwmCode(73))
        assertEquals(211 to "Thunderstorm", WatchProtocol.wmoToOwmCode(95))
    }

    @Test
    fun parseLine_handlesAllGadgetbridgeAndXiaoEventsWithTrailingSpace() {
        val ver = WatchProtocol.parseLine("{\"t\":\"ver\",\"fw\":\"1.1.023\",\"hw\":\"BANGLEJS\"} \n")
        assertEquals(WatchEvent.Version("1.1.023", "BANGLEJS"), ver)

        val status = WatchProtocol.parseLine("{\"t\":\"status\",\"bat\":84,\"chg\":1} ")
        assertEquals(WatchEvent.Status(84, true), status)

        val actRt = WatchProtocol.parseLine("{\"t\":\"act\",\"stp\":12,\"hrm\":0,\"rt\":0} ")
        assertEquals(WatchEvent.Activity(null, 12, 0, false), actRt)

        val actHist = WatchProtocol.parseLine("{\"t\":\"act\",\"ts\":1735142400000,\"stp\":145,\"hrm\":68,\"mov\":0} ")
        assertEquals(WatchEvent.Activity(1735142400000L, 145, 68, false), actHist)

        assertEquals(
            WatchEvent.ActFetchState("start"),
            WatchProtocol.parseLine("{\"t\":\"actfetch\",\"state\":\"start\"} ")
        )
        assertEquals(
            WatchEvent.MusicCommand("play"),
            WatchProtocol.parseLine("{\"t\":\"music\",\"n\":\"play\"} ")
        )
        assertEquals(
            WatchEvent.NotifyAction(99L, "dismiss"),
            WatchProtocol.parseLine("{\"t\":\"notify\",\"id\":99,\"n\":\"dismiss\"} ")
        )
        assertEquals(
            WatchEvent.FindPhone(true),
            WatchProtocol.parseLine("{\"t\":\"findPhone\",\"n\":true} ")
        )
        assertEquals(
            WatchEvent.ForceCalendarSync,
            WatchProtocol.parseLine("{\"t\":\"force_calendar_sync\",\"ids\":[]} ")
        )
    }

    @Test
    fun parseLine_handlesNativeXiaoExtensions() {
        val cfgEv = WatchProtocol.parseLine(
            "{\"t\":\"xw_cfg\",\"face\":2,\"accent\":3,\"night_red\":1,\"dual_tz\":-2,\"bri\":50,\"to\":15,\"h12\":0,\"wrist\":1,\"alert\":1,\"goal\":10000,\"slot\":0} "
        ) as WatchEvent.WatchConfigEvent
        assertEquals(2, cfgEv.config.watchFace)
        assertEquals(3, cfgEv.config.accentTheme)
        assertEquals(-2, cfgEv.config.dualTzOffsetH)
        assertFalse(cfgEv.config.timeFormat12h)
        assertEquals(10000, cfgEv.config.stepGoal)

        val almEv = WatchProtocol.parseLine(
            "{\"t\":\"xw_alm\",\"i\":1,\"h\":6,\"m\":45,\"en\":1,\"rep\":1} "
        ) as WatchEvent.WatchAlarmEvent
        assertEquals(WatchAlarm(1, 6, 45, true, true), almEv.alarm)

        val diagEv = WatchProtocol.parseLine(
            "{\"t\":\"xw_diag\",\"mv\":4012,\"bat\":82,\"chg\":0,\"stp\":3421,\"imu_ok\":1,\"slp_mv\":4020,\"slp_last\":1200,\"slp_tot\":48000,\"wk_t\":12,\"wk_i\":8,\"wk_b\":3,\"imu_flt\":19} "
        ) as WatchEvent.WatchDiagEvent
        assertEquals(4012, diagEv.diag.battMv)
        assertTrue(diagEv.diag.imuOk)
        assertEquals(19L, diagEv.diag.imuFiltered)

        val prompt = WatchProtocol.parseLine("\r\n>")
        assertTrue(prompt is WatchEvent.RawLine)
        assertNull((WatchProtocol.parseLine("{\"t\":\"act\",\"stp\":5,\"hrm\":0,\"rt\":0} ") as WatchEvent.Activity).timestampMs)
    }

    @Test
    fun buildCfgSet_serializesOnlyPatchedFields() {
        val line = WatchProtocol.buildCfgSet(WatchConfigPatch(accentTheme = 2, dualTzOffsetH = -1, timeFormat12h = false, deskMode = 2))
        val json = JSONObject(line.trim())
        assertEquals("xw_cfg_set", json.getString("t"))
        assertEquals(2, json.getInt("accent"))
        assertEquals(-1, json.getInt("dual_tz"))
        assertEquals(0, json.getInt("h12"))
        assertEquals(2, json.getInt("desk"))
        assertFalse(json.has("face"))
        assertFalse(json.has("bri"))
    }

    @Test
    fun parseLine_handlesDeskModeAndDefaultsForLegacyFw() {
        val modern = WatchProtocol.parseLine(
            "{\"t\":\"xw_cfg\",\"ver\":\"2.2.6\",\"face\":0,\"accent\":0,\"night_red\":0,\"dual_tz\":0,\"bri\":75,\"to\":15,\"h12\":1,\"wrist\":1,\"alert\":0,\"goal\":10000,\"slot\":0,\"desk\":2} "
        ) as WatchEvent.WatchConfigEvent
        assertEquals(2, modern.config.deskMode)

        val legacy = WatchProtocol.parseLine(
            "{\"t\":\"xw_cfg\",\"ver\":\"2.2.5\",\"face\":0,\"accent\":0,\"night_red\":0,\"dual_tz\":0,\"bri\":75,\"to\":15,\"h12\":1,\"wrist\":1,\"alert\":0,\"goal\":10000,\"slot\":0} "
        ) as WatchEvent.WatchConfigEvent
        assertEquals(1, legacy.config.deskMode)
    }

    @Test
    fun otaProtocolAndSemverCompare_workCorrectly() {
        assertEquals("{\"t\":\"xw_ota\"}\n", WatchProtocol.buildEnterOta())
        assertEquals(WatchEvent.OtaAck, WatchProtocol.parseLine("{\"t\":\"xw_ota_ack\"} "))

        val cfg = WatchProtocol.parseLine(
            "{\"t\":\"xw_cfg\",\"ver\":\"2.1.0\",\"face\":1,\"accent\":0,\"night_red\":0,\"dual_tz\":0,\"bri\":75,\"to\":10,\"h12\":1,\"wrist\":1,\"alert\":0,\"goal\":8000,\"slot\":0} "
        ) as WatchEvent.WatchConfigEvent
        assertEquals("2.1.0", cfg.config.xwVersion)

        val diag = WatchProtocol.parseLine(
            "{\"t\":\"xw_diag\",\"ver\":\"2.1.0\",\"mv\":4000,\"bat\":80,\"chg\":0,\"stp\":100,\"imu_ok\":1,\"slp_mv\":4000,\"slp_last\":10,\"slp_tot\":100,\"wk_t\":1,\"wk_i\":1,\"wk_b\":1,\"imu_flt\":2} "
        ) as WatchEvent.WatchDiagEvent
        assertEquals("2.1.0", diag.diag.xwVersion)

        assertTrue(FirmwareUpdateRepository.compareSemver("v2.1.0", "2.0.0") > 0)
        assertTrue(FirmwareUpdateRepository.compareSemver("2.0.9", "v2.1.0") < 0)
        assertEquals(0, FirmwareUpdateRepository.compareSemver("v2.1.0", "2.1.0"))
        assertTrue(FirmwareUpdateRepository.compareSemver("v2.1.1-rc1", "2.1.0") > 0)
    }

    @Test
    fun parseLine_parsesUppercaseWatchNotifyDismiss() {
        val ev = WatchProtocol.parseLine("{\"t\":\"notify\",\"id\":1001,\"n\":\"DISMISS\"} ")
        assertEquals(WatchEvent.NotifyAction(1001L, "DISMISS"), ev)
    }
}
