package com.xiaowatch.companion.service

import android.Manifest
import android.annotation.SuppressLint
import android.content.ContentResolver
import android.content.Context
import android.content.pm.PackageManager
import android.database.Cursor
import android.net.Uri
import android.provider.CalendarContract
import androidx.core.content.ContextCompat
import com.xiaowatch.companion.data.UserPrefs
import com.xiaowatch.companion.protocol.WatchProtocol
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.util.Calendar
import java.util.TimeZone

data class DeviceCalendar(
    val id: Long,
    val displayName: String,
    val accountName: String,
    val color: Int
)

data class UpcomingCalendarEvent(
    val id: Long,
    val title: String,
    val location: String,
    val startEpochSec: Long,
    val durationSec: Long,
    val allDay: Boolean
)

/**
 * Direct Android CalendarContract reader (replaces Gadgetbridge + external calendar sync!).
 * Preserves exact 00:00:00 UTC timestamps for all-day events so XiaoWatch's gadgetbridge.c
 * never shifts them one day early.
 */
class CalendarSyncManager(private val context: Context) {

    private var lastPushedIds: Set<Long> = emptySet()

    fun hasCalendarPermission(): Boolean =
        ContextCompat.checkSelfPermission(
            context, Manifest.permission.READ_CALENDAR
        ) == PackageManager.PERMISSION_GRANTED

    suspend fun listDeviceCalendars(): List<DeviceCalendar> = withContext(Dispatchers.IO) {
        if (!hasCalendarPermission()) return@withContext emptyList()
        val uri = CalendarContract.Calendars.CONTENT_URI
        val projection = arrayOf(
            CalendarContract.Calendars._ID,
            CalendarContract.Calendars.CALENDAR_DISPLAY_NAME,
            CalendarContract.Calendars.ACCOUNT_NAME,
            CalendarContract.Calendars.CALENDAR_COLOR,
            CalendarContract.Calendars.VISIBLE
        )
        val out = mutableListOf<DeviceCalendar>()
        runCatching {
            context.contentResolver.query(uri, projection, "${CalendarContract.Calendars.VISIBLE} = 1", null, null)
                ?.use { c ->
                    while (c.moveToNext()) {
                        out.add(
                            DeviceCalendar(
                                id = c.getLong(0),
                                displayName = c.getString(1) ?: "Calendar",
                                accountName = c.getString(2) ?: "",
                                color = c.getInt(3)
                            )
                        )
                    }
                }
        }
        out
    }

    @SuppressLint("Range")
    suspend fun queryUpcomingEvents(prefs: UserPrefs): List<UpcomingCalendarEvent> =
        withContext(Dispatchers.IO) {
            if (!hasCalendarPermission()) return@withContext emptyList()
            val nowMs = System.currentTimeMillis()
            val startOfToday = Calendar.getInstance().apply {
                set(Calendar.HOUR_OF_DAY, 0)
                set(Calendar.MINUTE, 0)
                set(Calendar.SECOND, 0)
                set(Calendar.MILLISECOND, 0)
            }.timeInMillis
            val endMs = nowMs + 14L * 86_400_000L

            val builder = CalendarContract.Instances.CONTENT_URI.buildUpon()
            android.content.ContentUris.appendId(builder, startOfToday - 43_200_000L)
            android.content.ContentUris.appendId(builder, endMs)
            val uri: Uri = builder.build()

            val projection = arrayOf(
                CalendarContract.Instances.EVENT_ID,
                CalendarContract.Instances.CALENDAR_ID,
                CalendarContract.Instances.TITLE,
                CalendarContract.Instances.EVENT_LOCATION,
                CalendarContract.Instances.BEGIN,
                CalendarContract.Instances.END,
                CalendarContract.Instances.ALL_DAY
            )

            val allowedIds = if (prefs.calendarSyncAll) null else prefs.selectedCalendarIds.mapNotNull { it.toLongOrNull() }.toSet()
            val cr: ContentResolver = context.contentResolver
            val events = mutableListOf<UpcomingCalendarEvent>()

            runCatching {
                cr.query(
                    uri,
                    projection,
                    null,
                    null,
                    "${CalendarContract.Instances.BEGIN} ASC"
                )?.use { cursor ->
                    collectEvents(cursor, allowedIds, startOfToday, events)
                }
            }
            events.distinctBy { "${it.id}_${it.startEpochSec}" }
                .take(WatchProtocol.MAX_CAL_EVENTS)
        }

    private fun collectEvents(
        cursor: Cursor,
        allowedCalIds: Set<Long>?,
        startOfTodayLocalMs: Long,
        out: MutableList<UpcomingCalendarEvent>
    ) {
        val utcMidnightTodaySec = utcDateMidnightSecFromLocalMs(startOfTodayLocalMs)
        while (cursor.moveToNext() && out.size < WatchProtocol.MAX_CAL_EVENTS * 2) {
            val calId = cursor.getLong(1)
            if (allowedCalIds != null && !allowedCalIds.contains(calId)) continue

            val eventId = cursor.getLong(0)
            val title = cursor.getString(2).orEmpty().ifBlank { "(Untitled)" }
            val location = cursor.getString(3).orEmpty()
            val beginMs = cursor.getLong(4)
            val endMs = cursor.getLong(5)
            val allDay = cursor.getInt(6) != 0

            val startSec = beginMs / 1000L
            val durSec = ((endMs - beginMs) / 1000L).coerceAtLeast(if (allDay) 86_400L else 0L)

            if (allDay) {
                // Android stores all-day event BEGIN at 00:00:00 UTC of that calendar date.
                if (startSec + durSec <= utcMidnightTodaySec) continue
            } else {
                if (endMs <= System.currentTimeMillis() - 60_000L) continue
            }

            // Generate deterministic unique id per instance so recurring events don't overwrite each other
            val instanceId = if (eventId != 0L) (eventId * 10_000L + ((startSec / 86_400L) % 9999L)) else startSec
            out.add(
                UpcomingCalendarEvent(
                    id = instanceId,
                    title = title,
                    location = location,
                    startEpochSec = startSec,
                    durationSec = durSec,
                    allDay = allDay
                )
            )
        }
    }

    private fun utcDateMidnightSecFromLocalMs(localMs: Long): Long {
        val localCal = Calendar.getInstance().apply { timeInMillis = localMs }
        val utcCal = Calendar.getInstance(TimeZone.getTimeZone("UTC")).apply {
            clear()
            set(
                localCal.get(Calendar.YEAR),
                localCal.get(Calendar.MONTH),
                localCal.get(Calendar.DAY_OF_MONTH),
                0, 0, 0
            )
        }
        return utcCal.timeInMillis / 1000L
    }

    /**
     * Build delta commands (deletions for removed events + upserts for up to 16 upcoming events).
     */
    suspend fun buildSyncCommands(prefs: UserPrefs): Pair<List<String>, List<UpcomingCalendarEvent>> {
        val upcoming = queryUpcomingEvents(prefs)
        val newIds = upcoming.map { it.id }.toSet()
        val cmds = mutableListOf<String>()

        for (removed in (lastPushedIds - newIds)) {
            cmds.add(WatchProtocol.buildCalendarDelete(removed))
        }
        for (ev in upcoming) {
            cmds.add(
                WatchProtocol.buildCalendarEvent(
                    id = ev.id,
                    timestampSec = ev.startEpochSec,
                    durationSec = ev.durationSec,
                    allDay = ev.allDay,
                    title = ev.title,
                    location = ev.location
                )
            )
        }
        lastPushedIds = newIds
        return cmds to upcoming
    }

    fun resetCache() {
        lastPushedIds = emptySet()
    }
}
