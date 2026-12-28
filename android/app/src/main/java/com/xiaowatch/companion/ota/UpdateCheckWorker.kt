package com.xiaowatch.companion.ota

import android.content.Context
import androidx.work.Constraints
import androidx.work.CoroutineWorker
import androidx.work.ExistingPeriodicWorkPolicy
import androidx.work.NetworkType
import androidx.work.PeriodicWorkRequestBuilder
import androidx.work.WorkManager
import androidx.work.WorkerParameters
import com.xiaowatch.companion.BuildConfig
import com.xiaowatch.companion.XiaoWatchApp
import kotlinx.coroutines.flow.first
import java.util.concurrent.TimeUnit

/**
 * Periodic background worker (every 6 hours, network-constrained) that checks GitHub Releases
 * for newer XiaoWatch Companion APK and XiaoWatch firmware releases and posts deduplicated
 * Android notifications.
 */
class UpdateCheckWorker(
    appContext: Context,
    params: WorkerParameters
) : CoroutineWorker(appContext, params) {

    companion object {
        private const val WORK_NAME = "xiaowatch_update_check"

        fun schedule(context: Context) {
            val constraints = Constraints.Builder()
                .setRequiredNetworkType(NetworkType.CONNECTED)
                .build()
            val request = PeriodicWorkRequestBuilder<UpdateCheckWorker>(6, TimeUnit.HOURS)
                .setConstraints(constraints)
                .build()
            WorkManager.getInstance(context).enqueueUniquePeriodicWork(
                WORK_NAME,
                ExistingPeriodicWorkPolicy.KEEP,
                request
            )
        }
    }

    override suspend fun doWork(): Result {
        val app = applicationContext as? XiaoWatchApp ?: return Result.success()
        val container = app.container
        val prefs = container.prefs.prefsFlow.first()
        if (!prefs.updateNotificationsEnabled) {
            UpdateNotificationManager.cancelAll(applicationContext)
            return Result.success()
        }

        val repo = container.firmwareRepo

        // 1) Check Companion App APK release
        repo.fetchLatestAppRelease().onSuccess { appRelease ->
            if (appRelease != null && appRelease.hasApkAsset) {
                val latestApkVer = appRelease.apkVersion
                if (FirmwareUpdateRepository.compareSemver(latestApkVer, BuildConfig.VERSION_NAME) <= 0) {
                    UpdateNotificationManager.cancelAppUpdateNotification(applicationContext)
                } else if (UpdateNotificationManager.shouldNotifyUpdate(
                        latestVersion = latestApkVer,
                        installedVersion = BuildConfig.VERSION_NAME,
                        lastNotifiedVersion = prefs.lastNotifiedAppVersion,
                        enabled = prefs.updateNotificationsEnabled
                    )
                ) {
                    if (UpdateNotificationManager.notifyAppUpdate(
                            applicationContext,
                            appRelease,
                            BuildConfig.VERSION_NAME
                        )
                    ) {
                        container.prefs.setLastNotifiedAppVersion(latestApkVer)
                    }
                }
            }
        }

        // 2) Check Watch Firmware release (use live connected version, falling back to last known)
        val watchVer = container.ble.liveState.value.xwVersion
            .ifBlank { prefs.lastKnownWatchVersion }
            .trim()
        if (watchVer.isNotBlank()) {
            repo.fetchLatestRelease().onSuccess { fwRelease ->
                if (FirmwareUpdateRepository.compareSemver(fwRelease.version, watchVer) <= 0) {
                    UpdateNotificationManager.cancelWatchUpdateNotification(applicationContext)
                } else if (UpdateNotificationManager.shouldNotifyUpdate(
                        latestVersion = fwRelease.version,
                        installedVersion = watchVer,
                        lastNotifiedVersion = prefs.lastNotifiedFwVersion,
                        enabled = prefs.updateNotificationsEnabled
                    )
                ) {
                    if (UpdateNotificationManager.notifyWatchFirmwareUpdate(
                            applicationContext,
                            fwRelease,
                            watchVer
                        )
                    ) {
                        container.prefs.setLastNotifiedFwVersion(fwRelease.version)
                    }
                }
            }
        }

        return Result.success()
    }
}
