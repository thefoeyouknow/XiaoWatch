package com.xiaowatch.companion.ui

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.BatteryChargingFull
import androidx.compose.material.icons.rounded.Bluetooth
import androidx.compose.material.icons.rounded.BluetoothConnected
import androidx.compose.material.icons.rounded.BluetoothSearching
import androidx.compose.material.icons.rounded.CalendarMonth
import androidx.compose.material.icons.rounded.DirectionsWalk
import androidx.compose.material.icons.rounded.Favorite
import androidx.compose.material.icons.rounded.NotificationsActive
import androidx.compose.material.icons.rounded.Sync
import androidx.compose.material.icons.rounded.SystemUpdate
import androidx.compose.material.icons.rounded.Vibration
import androidx.compose.material.icons.rounded.WbSunny
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.xiaowatch.companion.ble.BleConnectionState
import com.xiaowatch.companion.ota.OtaStage
import com.xiaowatch.companion.ui.theme.XiaoColors
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.math.roundToInt

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun DashboardScreen(
    vm: MainViewModel,
    onRequestCompanionPair: () -> Unit,
    onEnsureBlePermissions: () -> Boolean
) {
    val state by vm.liveState.collectAsState()
    val prefs by vm.prefs.collectAsState()
    val steps by vm.todaySteps.collectAsState()
    val hr by vm.latestHeartRate.collectAsState()
    val events by vm.upcomingEvents.collectAsState()
    val scanResults by vm.scanResults.collectAsState()
    val finding by vm.findingWatch.collectAsState()
    val otaState by vm.otaState.collectAsState()

    var showScanner by remember { mutableStateOf(false) }
    var showOtaConfirm by remember { mutableStateOf(false) }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(horizontal = 16.dp, vertical = 12.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp)
    ) {
        // Watch Hero Card
        Card(
            shape = RoundedCornerShape(22.dp),
            colors = CardDefaults.cardColors(containerColor = XiaoColors.Surface),
            modifier = Modifier
                .fillMaxWidth()
                .border(1.dp, XiaoColors.Border, RoundedCornerShape(22.dp))
        ) {
            Column(modifier = Modifier.padding(18.dp)) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.SpaceBetween
                ) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        BatteryRing(
                            pct = state.batteryPct,
                            connected = state.isConnected,
                            charging = state.charging
                        )
                        Spacer(Modifier.width(16.dp))
                        Column {
                            Text(
                                text = state.deviceName.ifBlank { prefs.pairedName.ifBlank { "XiaoWatch" } },
                                style = MaterialTheme.typography.headlineSmall
                            )
                            Spacer(Modifier.height(4.dp))
                            StatusPill(
                                label = vm.connectionLabel(state.connectionState),
                                connected = state.isConnected,
                                active = state.connectionState == BleConnectionState.SCANNING ||
                                    state.connectionState == BleConnectionState.CONNECTING ||
                                    state.connectionState == BleConnectionState.DISCOVERING
                            )
                            Spacer(Modifier.height(4.dp))
                            val meta = buildList {
                                if (state.firmwareVersion.isNotBlank()) add("FW ${state.firmwareVersion}")
                                if (state.isConnected && state.rssi != 0) add("${state.rssi} dBm")
                                if (state.isConnected) add("MTU ${state.mtu}")
                            }.joinToString(" • ")
                            Text(
                                text = meta.ifBlank { "Tap Pair / Scan to connect" },
                                style = MaterialTheme.typography.bodySmall
                            )
                        }
                    }
                }

                Spacer(Modifier.height(14.dp))

                if (state.isConnected) {
                    Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                        Button(
                            onClick = { vm.syncAll() },
                            modifier = Modifier.weight(1f),
                            colors = ButtonDefaults.buttonColors(containerColor = XiaoColors.Cyan, contentColor = Color(0xFF001C24))
                        ) {
                            Icon(Icons.Rounded.Sync, contentDescription = null, modifier = Modifier.size(18.dp))
                            Spacer(Modifier.width(6.dp))
                            Text("Sync All")
                        }
                        OutlinedButton(
                            onClick = { vm.disconnect() },
                            modifier = Modifier.weight(1f)
                        ) {
                            Text("Disconnect")
                        }
                    }
                } else {
                    Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                        Button(
                            onClick = {
                                if (onEnsureBlePermissions()) {
                                    if (prefs.pairedMac.isNotBlank()) {
                                        vm.reconnectSaved()
                                    } else {
                                        vm.startScan()
                                        showScanner = true
                                    }
                                }
                            },
                            modifier = Modifier.weight(1f),
                            colors = ButtonDefaults.buttonColors(containerColor = XiaoColors.Cyan, contentColor = Color(0xFF001C24))
                        ) {
                            Icon(Icons.Rounded.BluetoothSearching, contentDescription = null, modifier = Modifier.size(18.dp))
                            Spacer(Modifier.width(6.dp))
                            Text(if (prefs.pairedMac.isNotBlank()) "Reconnect" else "Pair Watch")
                        }
                        OutlinedButton(
                            onClick = {
                                if (onEnsureBlePermissions()) {
                                    vm.startScan()
                                    showScanner = true
                                }
                            },
                            modifier = Modifier.weight(1f)
                        ) {
                            Text("Scan")
                        }
                    }
                }

                if (state.lastError.isNotBlank()) {
                    Spacer(Modifier.height(8.dp))
                    Text(
                        text = state.lastError,
                        color = XiaoColors.Crimson,
                        style = MaterialTheme.typography.bodySmall
                    )
                }
            }
        }

        // Prominent Firmware Update Card (shown when GitHub has a newer release or OTA is active)
        if (otaState.stage == OtaStage.UPDATE_AVAILABLE ||
            otaState.stage == OtaStage.DOWNLOADING ||
            otaState.stage == OtaStage.REBOOTING_DFU ||
            otaState.stage == OtaStage.SCANNING_DFU ||
            otaState.stage == OtaStage.FLASHING
        ) {
            val rel = otaState.latestRelease
            Card(
                shape = RoundedCornerShape(18.dp),
                colors = CardDefaults.cardColors(containerColor = XiaoColors.Cyan.copy(alpha = 0.12f)),
                modifier = Modifier
                    .fillMaxWidth()
                    .border(1.dp, XiaoColors.Cyan.copy(alpha = 0.55f), RoundedCornerShape(18.dp))
            ) {
                Column(modifier = Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Icon(Icons.Rounded.SystemUpdate, contentDescription = null, tint = XiaoColors.Cyan)
                        Spacer(Modifier.width(8.dp))
                        val fromVer = state.xwVersion.ifBlank { "current" }
                        Text(
                            text = if (otaState.stage == OtaStage.UPDATE_AVAILABLE)
                                "Firmware Update: v$fromVer → ${rel?.tagName.orEmpty()}"
                            else
                                otaState.statusMessage.ifBlank { "Updating watch…" },
                            style = MaterialTheme.typography.titleMedium
                        )
                    }
                    if (otaState.stage == OtaStage.UPDATE_AVAILABLE && rel != null) {
                        Text(
                            text = rel.notes.lineSequence().firstOrNull { it.isNotBlank() } ?: rel.title,
                            style = MaterialTheme.typography.bodySmall,
                            maxLines = 2,
                            overflow = TextOverflow.Ellipsis
                        )
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            Button(
                                onClick = { showOtaConfirm = true },
                                enabled = state.isConnected && rel.hasOtaAsset,
                                colors = ButtonDefaults.buttonColors(containerColor = XiaoColors.Cyan, contentColor = Color(0xFF001C24))
                            ) {
                                Text(if (rel.hasOtaAsset) "Update Watch" else "No OTA .zip in Release")
                            }
                        }
                    } else {
                        val pct = if (otaState.stage == OtaStage.DOWNLOADING) otaState.downloadPct else otaState.flashPct
                        LinearProgressIndicator(
                            progress = { (pct / 100f).coerceIn(0f, 1f) },
                            modifier = Modifier.fillMaxWidth().height(7.dp),
                            color = XiaoColors.Cyan,
                            trackColor = XiaoColors.SurfaceElevated
                        )
                    }
                }
            }
        }

        // Quick Action Row
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            QuickActionButton(
                modifier = Modifier.weight(1f),
                icon = Icons.Rounded.Vibration,
                label = if (finding) "Stop Ring" else "Find Watch",
                tint = if (finding) XiaoColors.Crimson else XiaoColors.Amber,
                onClick = { vm.toggleFindWatch() }
            )
            QuickActionButton(
                modifier = Modifier.weight(1f),
                icon = Icons.Rounded.NotificationsActive,
                label = "Test Alert",
                tint = XiaoColors.Cyan,
                onClick = { vm.sendTestNotification() }
            )
            QuickActionButton(
                modifier = Modifier.weight(1f),
                icon = Icons.Rounded.WbSunny,
                label = "Weather",
                tint = XiaoColors.Emerald,
                onClick = { vm.syncWeatherNow() }
            )
        }

        // 2x2 Glanceable Cards
        Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            val goal = prefs.dailyStepGoal.coerceAtLeast(1)
            val pct = ((steps * 100f) / goal).roundToInt().coerceIn(0, 999)
            GlanceCard(
                modifier = Modifier.weight(1f),
                icon = Icons.Rounded.DirectionsWalk,
                tint = XiaoColors.Emerald,
                title = "Steps Today",
                value = "%,d".format(steps),
                subtitle = String.format(Locale.getDefault(), "%d%% of %,d goal", pct, goal)
            )

            val w = prefs.lastWeather
            val tempStr = if (w.isValid) {
                if (prefs.useMetric) "${w.tempK - 273}°C" else "${((w.tempK - 273.15) * 9 / 5 + 32).roundToInt()}°F"
            } else "--"
            val hiLo = if (w.isValid) {
                if (prefs.useMetric) "${w.condition} • ${w.loK - 273}–${w.hiK - 273}°"
                else "${w.condition} • ${((w.loK - 273.15) * 9 / 5 + 32).roundToInt()}–${((w.hiK - 273.15) * 9 / 5 + 32).roundToInt()}°"
            } else "Tap Weather to sync"
            GlanceCard(
                modifier = Modifier.weight(1f),
                icon = Icons.Rounded.WbSunny,
                tint = XiaoColors.Amber,
                title = w.location.ifBlank { "Weather" },
                value = tempStr,
                subtitle = hiLo
            )
        }

        Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            val nextEv = events.firstOrNull()
            val evTitle = nextEv?.title ?: "No events"
            val evTime = nextEv?.let {
                if (it.allDay) "All day"
                else SimpleDateFormat("EEE h:mm a", Locale.getDefault()).format(Date(it.startEpochSec * 1000L))
            } ?: "${events.size} synced"
            GlanceCard(
                modifier = Modifier.weight(1f),
                icon = Icons.Rounded.CalendarMonth,
                tint = XiaoColors.Ice,
                title = "Next Event",
                value = evTitle,
                subtitle = evTime,
                compactValue = true
            )

            val bpm = if (state.latestHrm > 0) state.latestHrm else (hr?.bpm ?: 0)
            GlanceCard(
                modifier = Modifier.weight(1f),
                icon = Icons.Rounded.Favorite,
                tint = XiaoColors.Crimson,
                title = "Heart Rate",
                value = if (bpm > 0) "$bpm BPM" else "Ready",
                subtitle = if (bpm > 0) "MAX30102 live" else "Awaiting MAX30102"
            )
        }

        // Sync timestamps card
        Card(
            shape = RoundedCornerShape(16.dp),
            colors = CardDefaults.cardColors(containerColor = XiaoColors.Surface),
            modifier = Modifier
                .fillMaxWidth()
                .border(1.dp, XiaoColors.Border, RoundedCornerShape(16.dp))
        ) {
            Column(modifier = Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Text("Protocol & Sync", style = MaterialTheme.typography.titleMedium)
                val fmt = remember { SimpleDateFormat("h:mm a", Locale.getDefault()) }
                Text(
                    "Mode: ${if (state.supportsXwExtensions) "XiaoWatch Native + Gadgetbridge" else "Gadgetbridge-Compatible NUS"}",
                    style = MaterialTheme.typography.bodySmall
                )
                Text(
                    "Time: ${state.lastSyncTimeMs.formatTime(fmt)}  •  Weather: ${state.lastWeatherSyncMs.formatTime(fmt)}  •  Calendar: ${state.lastCalendarSyncMs.formatTime(fmt)}",
                    style = MaterialTheme.typography.bodySmall
                )
            }
        }
    }

    if (showOtaConfirm) {
        val rel = otaState.latestRelease
        if (rel != null) {
            AlertDialog(
                onDismissRequest = { showOtaConfirm = false },
                containerColor = XiaoColors.Surface,
                title = { Text("Push ${rel.tagName} over BLE?") },
                text = {
                    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Text(
                            "Watch will download ${rel.otaZipName}, reboot into AdaDFU bootloader, and flash wirelessly. Keep the watch close to your Pixel 10a.",
                            style = MaterialTheme.typography.bodySmall
                        )
                        if (rel.notes.isNotBlank()) {
                            Text(rel.notes.take(400), style = MaterialTheme.typography.bodySmall)
                        }
                    }
                },
                confirmButton = {
                    Button(
                        onClick = {
                            showOtaConfirm = false
                            vm.startOtaUpdate(rel)
                        },
                        colors = ButtonDefaults.buttonColors(containerColor = XiaoColors.Cyan, contentColor = Color(0xFF001C24))
                    ) { Text("Download & Flash") }
                },
                dismissButton = {
                    TextButton(onClick = { showOtaConfirm = false }) { Text("Cancel") }
                }
            )
        }
    }

    if (showScanner) {
        ModalBottomSheet(
            onDismissRequest = {
                vm.stopScan()
                showScanner = false
            },
            containerColor = XiaoColors.Surface
        ) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 20.dp, vertical = 8.dp)
            ) {
                Text("Pair XiaoWatch", style = MaterialTheme.typography.headlineSmall)
                Spacer(Modifier.height(6.dp))
                Text(
                    "Select your watch below, or use Android Companion pairing for best Pixel background reliability.",
                    style = MaterialTheme.typography.bodySmall
                )
                Spacer(Modifier.height(12.dp))
                OutlinedButton(
                    onClick = {
                        vm.stopScan()
                        showScanner = false
                        onRequestCompanionPair()
                    },
                    modifier = Modifier.fillMaxWidth()
                ) {
                    Icon(Icons.Rounded.BluetoothConnected, contentDescription = null, modifier = Modifier.size(18.dp))
                    Spacer(Modifier.width(8.dp))
                    Text("Android Companion Pairing (Recommended)")
                }
                Spacer(Modifier.height(12.dp))

                if (scanResults.isEmpty()) {
                    Text(
                        if (state.connectionState == BleConnectionState.SCANNING) "Scanning for NUS devices…" else "No watches found.",
                        style = MaterialTheme.typography.bodySmall,
                        modifier = Modifier.padding(vertical = 18.dp)
                    )
                } else {
                    LazyColumn(
                        verticalArrangement = Arrangement.spacedBy(8.dp),
                        modifier = Modifier.height(220.dp)
                    ) {
                        items(scanResults, key = { it.address }) { dev ->
                            Surface(
                                shape = RoundedCornerShape(14.dp),
                                color = XiaoColors.SurfaceElevated,
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .clickable {
                                        vm.pairAndConnect(dev.address, dev.name)
                                        showScanner = false
                                    }
                            ) {
                                Row(
                                    modifier = Modifier.padding(14.dp),
                                    verticalAlignment = Alignment.CenterVertically,
                                    horizontalArrangement = Arrangement.SpaceBetween
                                ) {
                                    Row(verticalAlignment = Alignment.CenterVertically) {
                                        Icon(Icons.Rounded.Bluetooth, contentDescription = null, tint = XiaoColors.Cyan)
                                        Spacer(Modifier.width(10.dp))
                                        Column {
                                            Text(dev.name, style = MaterialTheme.typography.titleMedium)
                                            Text(dev.address, style = MaterialTheme.typography.bodySmall)
                                        }
                                    }
                                    Text("${dev.rssi} dBm", style = MaterialTheme.typography.labelSmall)
                                }
                            }
                        }
                    }
                }

                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.End
                ) {
                    TextButton(onClick = { vm.startScan() }) { Text("Rescan") }
                    TextButton(onClick = { vm.stopScan(); showScanner = false }) { Text("Close") }
                }
                Spacer(Modifier.height(16.dp))
            }
        }
    }
}

private fun Long.formatTime(fmt: SimpleDateFormat): String =
    if (this <= 0L) "Never" else fmt.format(Date(this))

@Composable
private fun BatteryRing(pct: Int, connected: Boolean, charging: Boolean) {
    val ringColor = when {
        !connected -> XiaoColors.Border
        pct in 0..20 -> XiaoColors.Crimson
        charging -> XiaoColors.Emerald
        else -> XiaoColors.Cyan
    }
    val sweep = if (pct >= 0) (pct.coerceIn(0, 100) / 100f) * 360f else 360f
    Box(
        contentAlignment = Alignment.Center,
        modifier = Modifier.size(72.dp)
    ) {
        Canvas(modifier = Modifier.fillMaxSize()) {
            val stroke = Stroke(width = 7.dp.toPx(), cap = StrokeCap.Round)
            drawArc(
                color = XiaoColors.Border,
                startAngle = 0f,
                sweepAngle = 360f,
                useCenter = false,
                topLeft = Offset(stroke.width / 2, stroke.width / 2),
                size = Size(size.width - stroke.width, size.height - stroke.width),
                style = stroke
            )
            if (connected) {
                drawArc(
                    color = ringColor,
                    startAngle = -90f,
                    sweepAngle = sweep,
                    useCenter = false,
                    topLeft = Offset(stroke.width / 2, stroke.width / 2),
                    size = Size(size.width - stroke.width, size.height - stroke.width),
                    style = stroke
                )
            }
        }
        Column(horizontalAlignment = Alignment.CenterHorizontally) {
            if (charging && connected) {
                Icon(
                    Icons.Rounded.BatteryChargingFull,
                    contentDescription = "Charging",
                    tint = XiaoColors.Emerald,
                    modifier = Modifier.size(14.dp)
                )
            }
            Text(
                text = if (pct >= 0) "$pct%" else "--",
                fontWeight = FontWeight.Bold,
                fontSize = 16.sp,
                color = XiaoColors.TextPrimary
            )
        }
    }
}

@Composable
private fun StatusPill(label: String, connected: Boolean, active: Boolean) {
    val dotColor = when {
        connected -> XiaoColors.Emerald
        active -> XiaoColors.Amber
        else -> XiaoColors.TextSecondary
    }
    Row(
        verticalAlignment = Alignment.CenterVertically,
        modifier = Modifier
            .clip(RoundedCornerShape(50))
            .background(dotColor.copy(alpha = 0.16f))
            .padding(horizontal = 8.dp, vertical = 3.dp)
    ) {
        Box(
            modifier = Modifier
                .size(7.dp)
                .clip(CircleShape)
                .background(dotColor)
        )
        Spacer(Modifier.width(5.dp))
        Text(label, fontSize = 11.sp, fontWeight = FontWeight.SemiBold, color = dotColor)
    }
}

@Composable
private fun QuickActionButton(
    modifier: Modifier,
    icon: ImageVector,
    label: String,
    tint: Color,
    onClick: () -> Unit
) {
    Surface(
        shape = RoundedCornerShape(16.dp),
        color = XiaoColors.Surface,
        modifier = modifier
            .border(1.dp, XiaoColors.Border, RoundedCornerShape(16.dp))
            .clickable(onClick = onClick)
    ) {
        Column(
            modifier = Modifier.padding(vertical = 12.dp, horizontal = 8.dp),
            horizontalAlignment = Alignment.CenterHorizontally
        ) {
            Icon(icon, contentDescription = label, tint = tint, modifier = Modifier.size(22.dp))
            Spacer(Modifier.height(5.dp))
            Text(label, style = MaterialTheme.typography.labelSmall, color = XiaoColors.TextPrimary, maxLines = 1)
        }
    }
}

@Composable
private fun GlanceCard(
    modifier: Modifier,
    icon: ImageVector,
    tint: Color,
    title: String,
    value: String,
    subtitle: String,
    compactValue: Boolean = false
) {
    Card(
        shape = RoundedCornerShape(18.dp),
        colors = CardDefaults.cardColors(containerColor = XiaoColors.Surface),
        modifier = modifier
            .border(1.dp, XiaoColors.Border, RoundedCornerShape(18.dp))
    ) {
        Column(modifier = Modifier.padding(14.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Icon(icon, contentDescription = null, tint = tint, modifier = Modifier.size(18.dp))
                Spacer(Modifier.width(6.dp))
                Text(title, style = MaterialTheme.typography.labelSmall, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
            Spacer(Modifier.height(8.dp))
            Text(
                text = value,
                fontSize = if (compactValue) 16.sp else 24.sp,
                fontWeight = FontWeight.Bold,
                color = XiaoColors.TextPrimary,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis
            )
            Spacer(Modifier.height(3.dp))
            Text(subtitle, style = MaterialTheme.typography.bodySmall, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
    }
}
