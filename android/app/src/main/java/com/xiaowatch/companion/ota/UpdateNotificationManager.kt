package com.xiaowatch.companion.ota

import android.Manifest
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import androidx.core.app.NotificationCompat
import androidx.core.content.ContextCompat
import com.xiaowatch.companion.MainActivity

/**
 * Posts and clears deduplicated Android system notifications when a newer XiaoWatch
 * Companion APK or XiaoWatch firmware release is published on GitHub Releases.
 */
object UpdateNotificationManager {
    const val CHANNEL_UPDATES = "xiaowatch_updates"
    const val NOTIF_ID_APP_UPDATE = 1003
    const val NOTIF_ID_FW_UPDATE = 1004
    const val EXTRA_OPEN_DASHBOARD_UPDATES = "com.xiaowatch.companion.OPEN_DASHBOARD_UPDATES"

    /**
     * Pure decision logic for deduplicating update alerts:
     * - Returns false if alerts are disabled, or if either version is blank.
     * - Returns true only if [latestVersion] is strictly newer than [installedVersion]
     *   AND has not already been notified ([lastNotifiedVersion] < [latestVersion]).
     */
    fun shouldNotifyUpdate(
        latestVersion: String,
        installedVersion: String,
        lastNotifiedVersion: String,
        enabled: Boolean
    ): Boolean {
        if (!enabled) return false
        val latest = latestVersion.trim()
        val installed = installedVersion.trim()
        if (latest.isBlank() || installed.isBlank()) return false
        if (FirmwareUpdateRepository.compareSemver(latest, installed) <= 0) return false
        val lastNotified = lastNotifiedVersion.trim()
        if (lastNotified.isNotBlank() &&
            FirmwareUpdateRepository.compareSemver(latest, lastNotified) <= 0
        ) {
            return false
        }
        return true
    }

    fun ensureChannel(context: Context) {
        val nm = context.getSystemService(NotificationManager::class.java) ?: return
        val channel = NotificationChannel(
            CHANNEL_UPDATES,
            "Software Updates",
            NotificationManager.IMPORTANCE_DEFAULT
        ).apply {
            description = "Notifies when a newer XiaoWatch firmware or companion app release is available"
        }
        nm.createNotificationChannel(channel)
    }

    fun canPostNotifications(context: Context): Boolean {
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            ContextCompat.checkSelfPermission(context, Manifest.permission.POST_NOTIFICATIONS) ==
                PackageManager.PERMISSION_GRANTED
        } else {
            true
        }
    }

    fun notifyAppUpdate(
        context: Context,
        release: GithubReleaseInfo,
        installedVersion: String
    ): Boolean {
        if (!canPostNotifications(context)) return false
        ensureChannel(context)
        val nm = context.getSystemService(NotificationManager::class.java) ?: return false

        val openIntent = Intent(context, MainActivity::class.java).apply {
            flags = Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_CLEAR_TOP
            putExtra(EXTRA_OPEN_DASHBOARD_UPDATES, true)
        }
        val pi = PendingIntent.getActivity(
            context,
            NOTIF_ID_APP_UPDATE,
            openIntent,
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
        )

        val versionLabel = release.apkVersion.ifBlank { release.version }
        val notif = NotificationCompat.Builder(context, CHANNEL_UPDATES)
            .setSmallIcon(android.R.drawable.stat_sys_download_done)
            .setContentTitle("XiaoWatch App v$versionLabel available")
            .setContentText("Installed: v$installedVersion • Tap to download and install")
            .setStyle(
                NotificationCompat.BigTextStyle().bigText(
                    "XiaoWatch Companion v$versionLabel is available on GitHub (installed v$installedVersion). Tap to open the app and install."
                )
            )
            .setPriority(NotificationCompat.PRIORITY_DEFAULT)
            .setAutoCancel(true)
            .setContentIntent(pi)
            .build()

        nm.notify(NOTIF_ID_APP_UPDATE, notif)
        return true
    }

    fun notifyWatchFirmwareUpdate(
        context: Context,
        release: GithubReleaseInfo,
        installedWatchVersion: String
    ): Boolean {
        if (!canPostNotifications(context)) return false
        ensureChannel(context)
        val nm = context.getSystemService(NotificationManager::class.java) ?: return false

        val openIntent = Intent(context, MainActivity::class.java).apply {
            flags = Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_CLEAR_TOP
            putExtra(EXTRA_OPEN_DASHBOARD_UPDATES, true)
        }
        val pi = PendingIntent.getActivity(
            context,
            NOTIF_ID_FW_UPDATE,
            openIntent,
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
        )

        val notif = NotificationCompat.Builder(context, CHANNEL_UPDATES)
            .setSmallIcon(android.R.drawable.stat_sys_download_done)
            .setContentTitle("XiaoWatch Firmware v${release.version} available")
            .setContentText("Watch is on v$installedWatchVersion • Tap to update over BLE")
            .setStyle(
                NotificationCompat.BigTextStyle().bigText(
                    "XiaoWatch firmware v${release.version} is available on GitHub (watch is on v$installedWatchVersion). Tap to open XiaoWatch Companion and push over BLE."
                )
            )
            .setPriority(NotificationCompat.PRIORITY_DEFAULT)
            .setAutoCancel(true)
            .setContentIntent(pi)
            .build()

        nm.notify(NOTIF_ID_FW_UPDATE, notif)
        return true
    }

    fun cancelAppUpdateNotification(context: Context) {
        context.getSystemService(NotificationManager::class.java)?.cancel(NOTIF_ID_APP_UPDATE)
    }

    fun cancelWatchUpdateNotification(context: Context) {
        context.getSystemService(NotificationManager::class.java)?.cancel(NOTIF_ID_FW_UPDATE)
    }

    fun cancelAll(context: Context) {
        cancelAppUpdateNotification(context)
        cancelWatchUpdateNotification(context)
    }
}
