package com.xiaowatch.companion.service

import android.Manifest
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.content.pm.ServiceInfo
import android.media.AudioAttributes
import android.media.Ringtone
import android.media.RingtoneManager
import android.os.Build
import android.os.IBinder
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager
import androidx.core.app.NotificationCompat
import androidx.core.content.ContextCompat
import com.xiaowatch.companion.MainActivity
import com.xiaowatch.companion.R
import com.xiaowatch.companion.XiaoWatchApp
import com.xiaowatch.companion.ble.BleConnectionState
import com.xiaowatch.companion.data.ActivityBucketEntity
import com.xiaowatch.companion.data.HeartRateEntity
import com.xiaowatch.companion.protocol.WatchEvent
import com.xiaowatch.companion.protocol.WatchProtocol
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import java.text.SimpleDateFormat
import java.util.Calendar
import java.util.Date
import java.util.Locale
import java.util.TimeZone

/**
 * Persistent foreground service owning the XiaoWatch BLE session, automatic on-connect sync
 * (Time/TZ, actfetch, Weather, Calendar, xw_* config/alarms/diag), periodic refresh loop,
 * and Find My Phone ringing handler.
 */
class XiaoWatchBleService : Service() {

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private lateinit var callBridge: CallBridge
    private var findRingtone: Ringtone? = null
    private var lastConnectedFlag = false

    companion object {
        const val CHANNEL_BLE = "xiaowatch_ble"
        const val CHANNEL_FIND = "xiaowatch_find"
        const val NOTIF_ID_BLE = 1001
        const val NOTIF_ID_FIND = 1002

        const val ACTION_CONNECT = "com.xiaowatch.companion.ACTION_CONNECT"
        const val ACTION_DISCONNECT = "com.xiaowatch.companion.ACTION_DISCONNECT"
        const val ACTION_SYNC_ALL = "com.xiaowatch.companion.ACTION_SYNC_ALL"
        const val ACTION_STOP_FIND = "com.xiaowatch.companion.ACTION_STOP_FIND"
        const val EXTRA_MAC = "mac"
        const val EXTRA_NAME = "name"

        fun startIfPermitted(context: Context, mac: String = "", name: String = "") {
            val hasConnect = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                ContextCompat.checkSelfPermission(context, Manifest.permission.BLUETOOTH_CONNECT) ==
                    PackageManager.PERMISSION_GRANTED
            } else true
            if (!hasConnect) return

            val intent = Intent(context, XiaoWatchBleService::class.java).apply {
                if (mac.isNotBlank()) {
                    action = ACTION_CONNECT
                    putExtra(EXTRA_MAC, mac)
                    putExtra(EXTRA_NAME, name)
                }
            }
            ContextCompat.startForegroundService(context, intent)
        }

        fun sendAction(context: Context, action: String) {
            val intent = Intent(context, XiaoWatchBleService::class.java).apply { this.action = action }
            runCatching { context.startService(intent) }
        }
    }

    override fun onCreate() {
        super.onCreate()
        createChannels()
        startForegroundSafe("Waiting for XiaoWatch…")

        val app = application as XiaoWatchApp
        callBridge = CallBridge(
            context = this,
            isEnabled = { app.container.cachedPrefs.callAlertsEnabled },
            sendToWatch = { line -> app.container.ble.sendLine(line) }
        )
        callBridge.start()

        observeConnectionAndEvents(app)
        startPeriodicSyncLoop(app)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val app = application as XiaoWatchApp
        when (intent?.action) {
            ACTION_CONNECT -> {
                val mac = intent.getStringExtra(EXTRA_MAC).orEmpty()
                val name = intent.getStringExtra(EXTRA_NAME).orEmpty()
                if (mac.isNotBlank()) {
                    app.container.ble.connect(mac, name, enableAutoReconnect = true)
                }
            }
            ACTION_DISCONNECT -> {
                app.container.ble.disconnect(clearReconnect = true)
                updateNotification("Disconnected")
            }
            ACTION_SYNC_ALL -> scope.launch { runFullSync(app) }
            ACTION_STOP_FIND -> stopFindPhoneRing()
            null -> {
                scope.launch {
                    val prefs = app.container.prefs.prefsFlow.first()
                    if (prefs.autoReconnect && prefs.pairedMac.isNotBlank() && !app.container.ble.liveState.value.isConnected) {
                        app.container.ble.connect(prefs.pairedMac, prefs.pairedName, enableAutoReconnect = true)
                    }
                }
            }
        }
        return START_STICKY
    }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onDestroy() {
        stopFindPhoneRing()
        callBridge.stop()
        scope.cancel()
        super.onDestroy()
    }

    private fun observeConnectionAndEvents(app: XiaoWatchApp) {
        scope.launch {
            app.container.ble.liveState.collect { st ->
                val text = when (st.connectionState) {
                    BleConnectionState.CONNECTED -> {
                        val bat = if (st.batteryPct >= 0) " • ${st.batteryPct}%${if (st.charging) " ⚡" else ""}" else ""
                        "Connected$bat"
                    }
                    BleConnectionState.CONNECTING -> "Connecting…"
                    BleConnectionState.DISCOVERING -> "Handshaking…"
                    BleConnectionState.SCANNING -> "Scanning…"
                    BleConnectionState.DISCONNECTED -> "Disconnected"
                }
                updateNotification(text)

                if (st.isConnected && !lastConnectedFlag) {
                    lastConnectedFlag = true
                    delay(900L) // Let watch send initial greeting/version first
                    runFullSync(app)
                } else if (!st.isConnected) {
                    lastConnectedFlag = false
                }
            }
        }

        scope.launch {
            app.container.ble.events.collect { ev ->
                when (ev) {
                    is WatchEvent.Activity -> recordActivity(app, ev)
                    is WatchEvent.MusicCommand -> XiaoWatchNotificationListener.instance?.handleWatchMusicCommand(ev.cmd)
                    is WatchEvent.NotifyAction -> {
                        when {
                            ev.action.equals("dismiss", ignoreCase = true) ->
                                XiaoWatchNotificationListener.instance?.dismissFromWatch(ev.id)
                            ev.action.equals("dismiss_all", ignoreCase = true) ->
                                XiaoWatchNotificationListener.instance?.dismissAllFromWatch()
                        }
                    }
                    is WatchEvent.FindPhone -> if (ev.ring) startFindPhoneRing() else stopFindPhoneRing()
                    is WatchEvent.CallAction -> callBridge.handleWatchCallAction(ev.action)
                    WatchEvent.ForceCalendarSync -> scope.launch { syncCalendarNow(app, forceReset = true) }
                    else -> Unit
                }
            }
        }
    }

    private suspend fun recordActivity(app: XiaoWatchApp, ev: WatchEvent.Activity) {
        val dao = app.container.db.activityDao()
        val nowMs = System.currentTimeMillis()
        val bucketSec = if (ev.timestampMs != null && ev.timestampMs > 0L) {
            val sec = if (ev.timestampMs > 100_000_000_000L) ev.timestampMs / 1000L else ev.timestampMs
            (sec / 600L) * 600L
        } else {
            ((nowMs / 1000L) / 600L) * 600L
        }
        val cal = Calendar.getInstance().apply { timeInMillis = bucketSec * 1000L }
        val dateIso = SimpleDateFormat("yyyy-MM-dd", Locale.US).format(Date(cal.timeInMillis))
        val hour = cal.get(Calendar.HOUR_OF_DAY)

        val existing = dao.getBucket(bucketSec)
        val newSteps = if (ev.timestampMs != null) {
            // Historical actfetch buckets are authoritative totals for that 10-min slot
            ev.stepDelta
        } else {
            // Live rt:0 packets are incremental deltas
            (existing?.steps ?: 0) + ev.stepDelta
        }
        val newHrm = if (ev.hrm > 0) ev.hrm else (existing?.hrm ?: 0)
        dao.upsertBucket(ActivityBucketEntity(bucketSec, newSteps, newHrm, dateIso, hour))

        if (ev.hrm > 0) {
            dao.insertHeartRate(HeartRateEntity(if (ev.timestampMs != null) bucketSec * 1000L else nowMs, ev.hrm, 0))
        }
    }

    private fun startPeriodicSyncLoop(app: XiaoWatchApp) {
        scope.launch {
            var tick = 0
            while (isActive) {
                delay(30L * 60_000L) // Every 30 minutes
                if (app.container.ble.liveState.value.isConnected) {
                    syncWeatherNow(app)
                    tick++
                    if (tick % 2 == 0) {
                        syncTimeNow(app)
                        syncCalendarNow(app, forceReset = false)
                    }
                }
            }
        }
    }

    suspend fun runFullSync(app: XiaoWatchApp) {
        if (!app.container.ble.liveState.value.isConnected) return
        syncTimeNow(app)
        delay(80L)
        // Request historical 10-min buckets newer than our latest stored bucket (or last 24h)
        val latestBucket = app.container.db.activityDao().getLatestBucketEpochSec()
            ?: ((System.currentTimeMillis() / 1000L) - 86_400L)
        app.container.ble.sendLine(WatchProtocol.buildActFetch(latestBucket))
        delay(80L)
        syncWeatherNow(app)
        delay(80L)
        syncCalendarNow(app, forceReset = true)
        delay(80L)
        // Probe native xw_* extensions (harmlessly ignored by older firmware / Gadgetbridge)
        app.container.ble.sendLine(WatchProtocol.buildCfgGet())
        app.container.ble.sendLine(WatchProtocol.buildAlarmGet())
        app.container.ble.sendLine(WatchProtocol.buildDiagGet())
    }

    fun syncTimeNow(app: XiaoWatchApp) {
        val nowMs = System.currentTimeMillis()
        val tzMin = TimeZone.getDefault().getOffset(nowMs) / 60_000
        app.container.ble.sendLine(WatchProtocol.buildSetTime(nowMs / 1000L, tzMin))
        app.container.ble.markTimeSynced()
    }

    suspend fun syncWeatherNow(app: XiaoWatchApp) {
        val prefs = app.container.prefs.prefsFlow.first()
        val res = app.container.weather.fetchWeather(prefs)
        res.onSuccess { w ->
            app.container.prefs.saveCachedWeather(w)
            if (app.container.ble.liveState.value.isConnected) {
                app.container.ble.sendLine(
                    WatchProtocol.buildWeather(
                        tempK = w.tempK,
                        hiK = w.hiK,
                        loK = w.loK,
                        hum = w.hum,
                        rain = w.rain,
                        windKph = w.windKph,
                        owmCode = w.owmCode,
                        txt = w.condition,
                        loc = w.location
                    )
                )
                app.container.ble.markWeatherSynced()
            }
        }
    }

    suspend fun syncCalendarNow(app: XiaoWatchApp, forceReset: Boolean) {
        if (forceReset) app.container.calendar.resetCache()
        val prefs = app.container.prefs.prefsFlow.first()
        val (cmds, upcoming) = app.container.calendar.buildSyncCommands(prefs)
        app.container.updateUpcomingEvents(upcoming)
        if (app.container.ble.liveState.value.isConnected) {
            cmds.forEach { cmd ->
                app.container.ble.sendLine(cmd)
                delay(35L)
            }
            app.container.ble.markCalendarSynced()
        }
    }

    private fun startFindPhoneRing() {
        stopFindPhoneRing()
        runCatching {
            val uri = RingtoneManager.getDefaultUri(RingtoneManager.TYPE_ALARM)
                ?: RingtoneManager.getDefaultUri(RingtoneManager.TYPE_RINGTONE)
            findRingtone = RingtoneManager.getRingtone(this, uri)?.apply {
                audioAttributes = AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_ALARM)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                    .build()
                play()
            }
        }
        vibratePulse()
        val stopIntent = PendingIntent.getService(
            this, 0,
            Intent(this, XiaoWatchBleService::class.java).apply { action = ACTION_STOP_FIND },
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
        )
        val n = NotificationCompat.Builder(this, CHANNEL_FIND)
            .setSmallIcon(android.R.drawable.ic_lock_idle_alarm)
            .setContentTitle("XiaoWatch is finding your phone")
            .setContentText("Tap to stop ringing")
            .setPriority(NotificationCompat.PRIORITY_HIGH)
            .setCategory(NotificationCompat.CATEGORY_ALARM)
            .setAutoCancel(true)
            .setContentIntent(stopIntent)
            .addAction(0, "Stop Ringing", stopIntent)
            .build()
        (getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager)
            ?.notify(NOTIF_ID_FIND, n)
    }

    private fun stopFindPhoneRing() {
        runCatching { findRingtone?.stop() }
        findRingtone = null
        getVibrator()?.cancel()
        (getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager)
            ?.cancel(NOTIF_ID_FIND)
    }

    private fun getVibrator(): Vibrator? =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            (getSystemService(Context.VIBRATOR_MANAGER_SERVICE) as? VibratorManager)?.defaultVibrator
        } else {
            @Suppress("DEPRECATION")
            getSystemService(Context.VIBRATOR_SERVICE) as? Vibrator
        }

    private fun vibratePulse() {
        val vib = getVibrator() ?: return
        val pattern = longArrayOf(0, 400, 200, 400, 200, 400)
        runCatching { vib.vibrate(VibrationEffect.createWaveform(pattern, 0)) }
    }

    private fun createChannels() {
        val nm = getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager ?: return
        nm.createNotificationChannel(
            NotificationChannel(
                CHANNEL_BLE,
                getString(R.string.ble_channel_name),
                NotificationManager.IMPORTANCE_LOW
            ).apply { description = getString(R.string.ble_channel_desc) }
        )
        nm.createNotificationChannel(
            NotificationChannel(
                CHANNEL_FIND,
                getString(R.string.find_channel_name),
                NotificationManager.IMPORTANCE_HIGH
            ).apply { description = getString(R.string.find_channel_desc) }
        )
    }

    private fun buildBleNotification(text: String): Notification {
        val openApp = PendingIntent.getActivity(
            this, 0,
            Intent(this, MainActivity::class.java),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
        )
        return NotificationCompat.Builder(this, CHANNEL_BLE)
            .setSmallIcon(android.R.drawable.stat_sys_data_bluetooth)
            .setContentTitle("XiaoWatch")
            .setContentText(text)
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .setContentIntent(openApp)
            .build()
    }

    private fun startForegroundSafe(text: String) {
        val n = buildBleNotification(text)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
            startForeground(NOTIF_ID_BLE, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE)
        } else {
            startForeground(NOTIF_ID_BLE, n)
        }
    }

    private fun updateNotification(text: String) {
        (getSystemService(Context.NOTIFICATION_SERVICE) as? NotificationManager)
            ?.notify(NOTIF_ID_BLE, buildBleNotification(text))
    }
}
