package com.xiaowatch.companion.ota

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.provider.Settings
import androidx.core.content.FileProvider
import com.xiaowatch.companion.BuildConfig
import com.xiaowatch.companion.data.AppPreferences
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import java.io.File

enum class AppUpdateStage {
    IDLE,
    CHECKING,
    UPDATE_AVAILABLE,
    UP_TO_DATE,
    DOWNLOADING,
    NEEDS_INSTALL_PERMISSION,
    READY_TO_INSTALL,
    ERROR
}

data class AppUpdateUiState(
    val stage: AppUpdateStage = AppUpdateStage.IDLE,
    val installedVersion: String = BuildConfig.VERSION_NAME,
    val installedVersionCode: Int = BuildConfig.VERSION_CODE,
    val latestRelease: GithubReleaseInfo? = null,
    val downloadPct: Int = 0,
    val downloadedApkPath: String = "",
    val statusMessage: String = "",
    val errorMessage: String = "",
    val checkedAtMs: Long = 0L
) {
    val isBusy: Boolean
        get() = stage == AppUpdateStage.CHECKING || stage == AppUpdateStage.DOWNLOADING
}

/**
 * Checks GitHub Releases for newer XiaoWatch Companion APK builds, downloads them to cache,
 * and hands off installation to Android's package installer via FileProvider.
 */
class AppUpdateController(
    private val context: Context,
    private val repo: FirmwareUpdateRepository,
    private val prefs: AppPreferences
) {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)

    private val _state = MutableStateFlow(AppUpdateUiState())
    val state: StateFlow<AppUpdateUiState> = _state.asStateFlow()

    fun checkForUpdate() {
        _state.update {
            it.copy(
                stage = AppUpdateStage.CHECKING,
                statusMessage = "Checking GitHub Releases…",
                errorMessage = ""
            )
        }
        scope.launch {
            repo.fetchLatestAppRelease().onSuccess { release ->
                if (release == null) {
                    _state.update {
                        it.copy(
                            stage = AppUpdateStage.UP_TO_DATE,
                            latestRelease = null,
                            statusMessage = "No APK published on GitHub Releases yet",
                            errorMessage = "",
                            checkedAtMs = System.currentTimeMillis()
                        )
                    }
                    return@onSuccess
                }
                val isNewer = FirmwareUpdateRepository.compareSemver(
                    release.apkVersion,
                    BuildConfig.VERSION_NAME
                ) > 0
                if (isNewer) {
                    val userPrefs = prefs.prefsFlow.first()
                    if (UpdateNotificationManager.shouldNotifyUpdate(
                            latestVersion = release.apkVersion,
                            installedVersion = BuildConfig.VERSION_NAME,
                            lastNotifiedVersion = userPrefs.lastNotifiedAppVersion,
                            enabled = userPrefs.updateNotificationsEnabled
                        )
                    ) {
                        if (UpdateNotificationManager.notifyAppUpdate(
                                context,
                                release,
                                BuildConfig.VERSION_NAME
                            )
                        ) {
                            prefs.setLastNotifiedAppVersion(release.apkVersion)
                        }
                    }
                } else {
                    UpdateNotificationManager.cancelAppUpdateNotification(context)
                }
                _state.update {
                    it.copy(
                        stage = if (isNewer) AppUpdateStage.UPDATE_AVAILABLE else AppUpdateStage.UP_TO_DATE,
                        latestRelease = release,
                        statusMessage = if (isNewer) {
                            "App update v${release.apkVersion} available"
                        } else {
                            "Up to date (v${BuildConfig.VERSION_NAME})"
                        },
                        errorMessage = "",
                        checkedAtMs = System.currentTimeMillis()
                    )
                }
            }.onFailure { err ->
                _state.update {
                    it.copy(
                        stage = AppUpdateStage.ERROR,
                        statusMessage = "",
                        errorMessage = err.message ?: "Failed to check app updates",
                        checkedAtMs = System.currentTimeMillis()
                    )
                }
            }
        }
    }

    fun downloadAndInstall(release: GithubReleaseInfo) {
        UpdateNotificationManager.cancelAppUpdateNotification(context)
        if (!release.hasApkAsset) {
            _state.update {
                it.copy(
                    stage = AppUpdateStage.ERROR,
                    statusMessage = "",
                    errorMessage = "Release ${release.tagName} has no APK asset."
                )
            }
            return
        }
        scope.launch {
            _state.update {
                it.copy(
                    stage = AppUpdateStage.DOWNLOADING,
                    latestRelease = release,
                    downloadPct = 0,
                    statusMessage = "Downloading ${release.apkName}…",
                    errorMessage = ""
                )
            }
            repo.downloadApk(release) { pct ->
                _state.update {
                    it.copy(
                        downloadPct = pct,
                        statusMessage = "Downloading app update… $pct%"
                    )
                }
            }.onSuccess { apkFile ->
                _state.update {
                    it.copy(
                        downloadedApkPath = apkFile.absolutePath,
                        downloadPct = 100
                    )
                }
                if (context.packageManager.canRequestPackageInstalls()) {
                    _state.update {
                        it.copy(
                            stage = AppUpdateStage.READY_TO_INSTALL,
                            statusMessage = "Opening installer…",
                            errorMessage = ""
                        )
                    }
                    launchInstaller(apkFile)
                } else {
                    _state.update {
                        it.copy(
                            stage = AppUpdateStage.NEEDS_INSTALL_PERMISSION,
                            statusMessage = "Allow installs from XiaoWatch Companion to finish updating.",
                            errorMessage = ""
                        )
                    }
                }
            }.onFailure { err ->
                _state.update {
                    it.copy(
                        stage = AppUpdateStage.ERROR,
                        statusMessage = "",
                        errorMessage = err.message ?: "APK download failed"
                    )
                }
            }
        }
    }

    fun installDownloadedApk() {
        val path = _state.value.downloadedApkPath
        val apkFile = if (path.isNotBlank()) File(path) else null
        if (apkFile == null || !apkFile.exists()) {
            val rel = _state.value.latestRelease
            if (rel != null && rel.hasApkAsset) {
                downloadAndInstall(rel)
            } else {
                _state.update {
                    it.copy(
                        stage = AppUpdateStage.ERROR,
                        statusMessage = "",
                        errorMessage = "Downloaded APK not found. Please download again."
                    )
                }
            }
            return
        }
        if (!context.packageManager.canRequestPackageInstalls()) {
            _state.update {
                it.copy(
                    stage = AppUpdateStage.NEEDS_INSTALL_PERMISSION,
                    statusMessage = "Allow installs from XiaoWatch Companion to finish updating.",
                    errorMessage = ""
                )
            }
            openInstallPermissionSettings()
            return
        }
        _state.update {
            it.copy(
                stage = AppUpdateStage.READY_TO_INSTALL,
                statusMessage = "Opening installer…",
                errorMessage = ""
            )
        }
        launchInstaller(apkFile)
    }

    fun openInstallPermissionSettings() {
        val intent = Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES).apply {
            data = Uri.parse("package:${context.packageName}")
            addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        }
        runCatching { context.startActivity(intent) }
            .onFailure { err ->
                _state.update {
                    it.copy(
                        stage = AppUpdateStage.ERROR,
                        statusMessage = "",
                        errorMessage = err.message ?: "Could not open install permission settings"
                    )
                }
            }
    }

    fun onHostResumed() {
        val cur = _state.value
        if (cur.stage == AppUpdateStage.NEEDS_INSTALL_PERMISSION &&
            context.packageManager.canRequestPackageInstalls() &&
            cur.downloadedApkPath.isNotBlank() &&
            File(cur.downloadedApkPath).exists()
        ) {
            _state.update {
                it.copy(
                    stage = AppUpdateStage.READY_TO_INSTALL,
                    statusMessage = "Permission granted — tap Install Now to finish updating.",
                    errorMessage = ""
                )
            }
        }
    }

    private fun launchInstaller(apkFile: File) {
        runCatching {
            val uri = FileProvider.getUriForFile(
                context,
                "${context.packageName}.fileprovider",
                apkFile
            )
            val intent = Intent(Intent.ACTION_VIEW).apply {
                setDataAndType(uri, "application/vnd.android.package-archive")
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_ACTIVITY_NEW_TASK)
            }
            context.startActivity(intent)
        }.onFailure { err ->
            _state.update {
                it.copy(
                    stage = AppUpdateStage.ERROR,
                    statusMessage = "",
                    errorMessage = err.message ?: "Failed to launch installer"
                )
            }
        }
    }
}
