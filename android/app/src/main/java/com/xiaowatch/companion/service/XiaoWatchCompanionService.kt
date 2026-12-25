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
    override fun onDeviceAppeared(address: String) {
        (application as? XiaoWatchApp)?.let { app ->
            XiaoWatchBleService.startIfPermitted(this, address)
        }
    }

    override fun onDeviceAppeared(associationInfo: AssociationInfo) {
        val mac = associationInfo.deviceMacAddress?.toString() ?: return
        XiaoWatchBleService.startIfPermitted(this, mac)
    }

    override fun onDeviceDisappeared(address: String) {
        // Keep foreground service managing gentle backoff reconnect
    }
}
