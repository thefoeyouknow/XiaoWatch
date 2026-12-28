package com.xiaowatch.companion.service

import android.companion.AssociationInfo
import android.companion.CompanionDeviceService
import android.os.Build
import androidx.annotation.RequiresApi
import com.xiaowatch.companion.XiaoWatchApp

/**
 * CompanionDeviceService (Android 12+) lets Android keep XiaoWatch presence alive across Doze.
 */
@RequiresApi(Build.VERSION_CODES.S)
class XiaoWatchCompanionService : CompanionDeviceService() {
    @Deprecated("Deprecated in Android 13+; kept for Android 12 compatibility")
    override fun onDeviceAppeared(address: String) {
        (application as? XiaoWatchApp)?.let {
            XiaoWatchBleService.startIfPermitted(this, address)
        }
    }

    @Deprecated("Deprecated in newer SDKs; kept for API 33+ compatibility")
    override fun onDeviceAppeared(associationInfo: AssociationInfo) {
        val mac = associationInfo.deviceMacAddress?.toString() ?: return
        XiaoWatchBleService.startIfPermitted(this, mac)
    }

    @Deprecated("Deprecated in Android 13+; kept for Android 12 compatibility")
    override fun onDeviceDisappeared(address: String) {
        // Keep foreground service managing gentle backoff reconnect
    }
}
