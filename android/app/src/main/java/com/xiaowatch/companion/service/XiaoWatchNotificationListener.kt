package com.xiaowatch.companion.service

import android.app.Notification
import android.content.ComponentName
import android.content.Context
import android.content.pm.PackageManager
import android.media.AudioManager
import android.media.MediaMetadata
import android.media.session.MediaController
import android.media.session.MediaSessionManager
import android.media.session.PlaybackState
import android.os.SystemClock
import android.service.notification.NotificationListenerService
import android.service.notification.StatusBarNotification
import android.view.KeyEvent
import com.xiaowatch.companion.XiaoWatchApp
import com.xiaowatch.companion.protocol.WatchProtocol
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicLong

/**
 * Bridges Android notifications (with per-app filtering & two-way dismiss) AND active
 * MediaSession playback info/controls directly to XiaoWatch.
 */
class XiaoWatchNotificationListener : NotificationListenerService() {

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private var mediaSessionManager: MediaSessionManager? = null
    private var activeController: MediaController? = null
    private var lastArtist = ""
    private var lastTrack = ""
    private var lastPlaying = false

    private val keyToId = ConcurrentHashMap<String, Long>()
    private val idToKey = ConcurrentHashMap<Long, String>()
    private val idCounter = AtomicLong(1000L)

    companion object {
        @Volatile
        var instance: XiaoWatchNotificationListener? = null
            private set

        fun isEnabled(context: Context): Boolean {
            val enabledListeners = android.provider.Settings.Secure.getString(
                context.contentResolver,
                "enabled_notification_listeners"
            ).orEmpty()
            return enabledListeners.contains(context.packageName)
        }
    }

    override fun onListenerConnected() {
        super.onListenerConnected()
        instance = this
        setupMediaBridge()
    }

    override fun onListenerDisconnected() {
        teardownMediaBridge()
        if (instance === this) instance = null
        super.onListenerDisconnected()
    }

    override fun onNotificationPosted(sbn: StatusBarNotification?) {
        val posted = sbn ?: return
        if (posted.packageName == packageName) return
        val notif = posted.notification ?: return
        // Ignore ongoing background services & group summary shells
        if ((notif.flags and Notification.FLAG_ONGOING_EVENT) != 0) return
        if ((notif.flags and Notification.FLAG_GROUP_SUMMARY) != 0) return

        val extras = notif.extras ?: return
        val title = extras.getCharSequence(Notification.EXTRA_TITLE)?.toString().orEmpty().trim()
        val body = (extras.getCharSequence(Notification.EXTRA_BIG_TEXT)
            ?: extras.getCharSequence(Notification.EXTRA_TEXT))?.toString().orEmpty().trim()
        if (title.isEmpty() && body.isEmpty()) return

        val app = application as? XiaoWatchApp ?: return
        scope.launch {
            val prefs = app.container.prefs.prefsFlow.first()
            if (!prefs.allowAllApps && !prefs.allowedPackages.contains(posted.packageName)) {
                return@launch
            }
            if (!app.container.ble.liveState.value.isConnected) return@launch

            val appName = resolveAppLabel(posted.packageName)
            val existingId = keyToId[posted.key]
            if (existingId != null) {
                app.container.ble.sendLine(WatchProtocol.buildNotifyUpdate(existingId, title, body))
            } else {
                val id = idCounter.incrementAndGet()
                keyToId[posted.key] = id
                idToKey[id] = posted.key
                app.container.ble.sendLine(WatchProtocol.buildNotify(id, appName, title, body))
            }
        }
    }

    override fun onNotificationRemoved(sbn: StatusBarNotification?) {
        val removed = sbn ?: return
        val id = keyToId.remove(removed.key) ?: return
        idToKey.remove(id)
        val app = application as? XiaoWatchApp ?: return
        if (app.container.ble.liveState.value.isConnected) {
            app.container.ble.sendLine(WatchProtocol.buildNotifyRemove(id))
        }
    }

    fun dismissFromWatch(id: Long) {
        val key = idToKey.remove(id) ?: return
        keyToId.remove(key)
        runCatching { cancelNotification(key) }
    }

    fun dismissAllFromWatch() {
        val keys = idToKey.values.toList()
        idToKey.clear()
        keyToId.clear()
        keys.forEach { key -> runCatching { cancelNotification(key) } }
    }

    // -------------------------------------------------------------------------
    // MediaSession Bridge (info + transport controls)
    // -------------------------------------------------------------------------

    private val sessionsListener = MediaSessionManager.OnActiveSessionsChangedListener { controllers ->
        attachController(controllers?.firstOrNull())
    }

    private val controllerCallback = object : MediaController.Callback() {
        override fun onMetadataChanged(metadata: MediaMetadata?) {
            pushCurrentMedia(metadata, activeController?.playbackState)
        }

        override fun onPlaybackStateChanged(state: PlaybackState?) {
            pushCurrentMedia(activeController?.metadata, state)
        }
    }

    private fun setupMediaBridge() {
        mediaSessionManager = getSystemService(Context.MEDIA_SESSION_SERVICE) as? MediaSessionManager
        val component = ComponentName(this, XiaoWatchNotificationListener::class.java)
        runCatching {
            mediaSessionManager?.addOnActiveSessionsChangedListener(sessionsListener, component)
            attachController(mediaSessionManager?.getActiveSessions(component)?.firstOrNull())
        }
    }

    private fun teardownMediaBridge() {
        runCatching { activeController?.unregisterCallback(controllerCallback) }
        activeController = null
        runCatching { mediaSessionManager?.removeOnActiveSessionsChangedListener(sessionsListener) }
    }

    private fun attachController(controller: MediaController?) {
        if (controller?.sessionToken == activeController?.sessionToken) return
        runCatching { activeController?.unregisterCallback(controllerCallback) }
        activeController = controller
        controller?.registerCallback(controllerCallback)
        if (controller != null) {
            pushCurrentMedia(controller.metadata, controller.playbackState)
        }
    }

    private fun pushCurrentMedia(metadata: MediaMetadata?, state: PlaybackState?) {
        val app = application as? XiaoWatchApp ?: return
        scope.launch {
            val prefs = app.container.prefs.prefsFlow.first()
            if (!prefs.mediaBridgeEnabled || !app.container.ble.liveState.value.isConnected) return@launch

            val artist = metadata?.getString(MediaMetadata.METADATA_KEY_ARTIST)
                ?: metadata?.getString(MediaMetadata.METADATA_KEY_ALBUM_ARTIST)
                ?: ""
            val track = metadata?.getString(MediaMetadata.METADATA_KEY_TITLE) ?: ""
            val playing = state?.state == PlaybackState.STATE_PLAYING

            if ((artist != lastArtist || track != lastTrack) && (artist.isNotBlank() || track.isNotBlank())) {
                lastArtist = artist
                lastTrack = track
                app.container.ble.sendLine(WatchProtocol.buildMusicInfo(artist, track))
            }
            if (playing != lastPlaying) {
                lastPlaying = playing
                app.container.ble.sendLine(WatchProtocol.buildMusicState(playing))
            }
        }
    }

    fun handleWatchMusicCommand(cmd: String) {
        val audio = getSystemService(Context.AUDIO_SERVICE) as? AudioManager ?: return
        val tc = activeController?.transportControls
        when (cmd) {
            "play" -> if (tc != null) tc.play() else dispatchMediaKey(audio, KeyEvent.KEYCODE_MEDIA_PLAY)
            "pause" -> if (tc != null) tc.pause() else dispatchMediaKey(audio, KeyEvent.KEYCODE_MEDIA_PAUSE)
            "next" -> if (tc != null) tc.skipToNext() else dispatchMediaKey(audio, KeyEvent.KEYCODE_MEDIA_NEXT)
            "previous", "prev" -> if (tc != null) tc.skipToPrevious() else dispatchMediaKey(audio, KeyEvent.KEYCODE_MEDIA_PREVIOUS)
            "volumeup" -> audio.adjustStreamVolume(AudioManager.STREAM_MUSIC, AudioManager.ADJUST_RAISE, AudioManager.FLAG_SHOW_UI)
            "volumedown" -> audio.adjustStreamVolume(AudioManager.STREAM_MUSIC, AudioManager.ADJUST_LOWER, AudioManager.FLAG_SHOW_UI)
        }
    }

    private fun dispatchMediaKey(audio: AudioManager, keyCode: Int) {
        val now = SystemClock.uptimeMillis()
        audio.dispatchMediaKeyEvent(KeyEvent(now, now, KeyEvent.ACTION_DOWN, keyCode, 0))
        audio.dispatchMediaKeyEvent(KeyEvent(now, now, KeyEvent.ACTION_UP, keyCode, 0))
    }

    private fun resolveAppLabel(pkg: String): String =
        runCatching {
            val ai = packageManager.getApplicationInfo(pkg, PackageManager.ApplicationInfoFlags.of(0))
            packageManager.getApplicationLabel(ai).toString()
        }.getOrElse { pkg.substringAfterLast('.') }
}
