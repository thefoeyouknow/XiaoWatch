@file:Suppress("DEPRECATION")

package com.xiaowatch.companion.service

import android.Manifest
import android.annotation.SuppressLint
import android.content.Context
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.provider.ContactsContract
import android.telecom.TelecomManager
import android.telephony.PhoneStateListener
import android.telephony.TelephonyCallback
import android.telephony.TelephonyManager
import androidx.core.content.ContextCompat
import com.xiaowatch.companion.protocol.WatchProtocol

/**
 * Monitors incoming phone calls and forwards caller ID + accept/reject actions to XiaoWatch.
 */
class CallBridge(
    private val context: Context,
    private val isEnabled: () -> Boolean,
    private val sendToWatch: (String) -> Unit
) {
    private val tm = context.getSystemService(Context.TELEPHONY_SERVICE) as? TelephonyManager
    private var lastState = TelephonyManager.CALL_STATE_IDLE
    private var started = false

    private var telephonyCallback: TelephonyCallback? = null
    @Suppress("DEPRECATION")
    private var legacyListener: PhoneStateListener? = null

    fun start() {
        val manager = tm ?: return
        if (started) return
        if (ContextCompat.checkSelfPermission(context, Manifest.permission.READ_PHONE_STATE)
            != PackageManager.PERMISSION_GRANTED
        ) return

        started = true
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            val cb = object : TelephonyCallback(), TelephonyCallback.CallStateListener {
                override fun onCallStateChanged(state: Int) {
                    handleState(state, "")
                }
            }
            telephonyCallback = cb
            runCatching { manager.registerTelephonyCallback(context.mainExecutor, cb) }
        } else {
            @Suppress("DEPRECATION")
            val listener = object : PhoneStateListener() {
                @Deprecated("Deprecated in Java")
                override fun onCallStateChanged(state: Int, phoneNumber: String?) {
                    handleState(state, phoneNumber.orEmpty())
                }
            }
            legacyListener = listener
            @Suppress("DEPRECATION")
            runCatching { manager.listen(listener, PhoneStateListener.LISTEN_CALL_STATE) }
        }
    }

    fun stop() {
        val manager = tm ?: return
        if (!started) return
        started = false
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            telephonyCallback?.let { runCatching { manager.unregisterTelephonyCallback(it) } }
            telephonyCallback = null
        } else {
            @Suppress("DEPRECATION")
            legacyListener?.let { runCatching { manager.listen(it, PhoneStateListener.LISTEN_NONE) } }
            legacyListener = null
        }
    }

    private fun handleState(state: Int, phoneNumber: String) {
        if (state == lastState) return
        lastState = state
        if (!isEnabled()) return

        when (state) {
            TelephonyManager.CALL_STATE_RINGING -> {
                val resolvedName = resolveContactName(phoneNumber)
                sendToWatch(
                    WatchProtocol.buildCall(
                        cmd = "incoming",
                        name = resolvedName.ifBlank { "Incoming Call" },
                        number = phoneNumber
                    )
                )
            }
            TelephonyManager.CALL_STATE_OFFHOOK -> {
                sendToWatch(WatchProtocol.buildCall(cmd = "accept"))
            }
            TelephonyManager.CALL_STATE_IDLE -> {
                sendToWatch(WatchProtocol.buildCall(cmd = "end"))
            }
        }
    }

    private fun resolveContactName(number: String): String {
        if (number.isBlank()) return ""
        if (ContextCompat.checkSelfPermission(context, Manifest.permission.READ_CONTACTS)
            != PackageManager.PERMISSION_GRANTED
        ) return ""
        return runCatching {
            val uri = Uri.withAppendedPath(
                ContactsContract.PhoneLookup.CONTENT_FILTER_URI,
                Uri.encode(number)
            )
            context.contentResolver.query(
                uri,
                arrayOf(ContactsContract.PhoneLookup.DISPLAY_NAME),
                null, null, null
            )?.use { c ->
                if (c.moveToFirst()) c.getString(0).orEmpty() else ""
            }.orEmpty()
        }.getOrDefault("")
    }

    @SuppressLint("MissingPermission")
    @Suppress("DEPRECATION")
    fun handleWatchCallAction(action: String) {
        val telecom = context.getSystemService(Context.TELECOM_SERVICE) as? TelecomManager ?: return
        if (ContextCompat.checkSelfPermission(context, Manifest.permission.ANSWER_PHONE_CALLS)
            != PackageManager.PERMISSION_GRANTED
        ) return

        when (action) {
            "accept", "answer" -> runCatching { telecom.acceptRingingCall() }
            "reject", "end" -> {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                    runCatching { telecom.endCall() }
                }
            }
        }
    }
}
