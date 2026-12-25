package com.xiaowatch.companion.ota

import android.app.Activity
import com.xiaowatch.companion.BuildConfig
import com.xiaowatch.companion.MainActivity
import no.nordicsemi.android.dfu.DfuBaseService

/**
 * Foreground DFU service backed by Nordic's Android DFU library (supports Adafruit nRF52
 * Bootloader Legacy DFU & Secure DFU over BLE).
 */
class XiaoWatchDfuService : DfuBaseService() {
    override fun getNotificationTarget(): Class<out Activity> = MainActivity::class.java
    override fun isDebug(): Boolean = BuildConfig.DEBUG
}
