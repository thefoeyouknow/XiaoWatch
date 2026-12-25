package com.xiaowatch.companion.service

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import com.xiaowatch.companion.XiaoWatchApp
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch

class BootReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        if (intent.action != Intent.ACTION_BOOT_COMPLETED) return
        val app = context.applicationContext as? XiaoWatchApp ?: return
        val pending = goAsync()
        CoroutineScope(Dispatchers.IO).launch {
            try {
                val prefs = app.container.prefs.prefsFlow.first()
                if (prefs.autoReconnect && prefs.pairedMac.isNotBlank()) {
                    XiaoWatchBleService.startIfPermitted(context, prefs.pairedMac)
                }
            } finally {
                pending.finish()
            }
        }
    }
}
