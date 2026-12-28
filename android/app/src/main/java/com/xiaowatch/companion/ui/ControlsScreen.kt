package com.xiaowatch.companion.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Alarm
import androidx.compose.material.icons.rounded.CalendarMonth
import androidx.compose.material.icons.rounded.InstallMobile
import androidx.compose.material.icons.rounded.Search
import androidx.compose.material.icons.rounded.SystemUpdate
import androidx.compose.material.icons.rounded.Tune
import androidx.compose.material.icons.rounded.WbSunny
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.Checkbox
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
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
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.xiaowatch.companion.ota.AppUpdateStage
import com.xiaowatch.companion.ota.OtaStage
import com.xiaowatch.companion.protocol.WatchAlarm
import com.xiaowatch.companion.protocol.WatchConfigPatch
import com.xiaowatch.companion.ui.theme.XiaoColors
import java.util.Locale
import kotlin.math.roundToInt

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun ControlsScreen(vm: MainViewModel) {
    val state by vm.liveState.collectAsState()
    val prefs by vm.prefs.collectAsState()
    val cityResults by vm.cityResults.collectAsState()
    val calendars by vm.deviceCalendars.collectAsState()
    val otaState by vm.otaState.collectAsState()
    val appUpdateState by vm.appUpdateState.collectAsState()
    val steps by vm.todaySteps.collectAsState()
    val cfg = state.config

    var cityQuery by remember { mutableStateOf(prefs.weatherCity) }
    var showOtaConfirm by remember { mutableStateOf(false) }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(horizontal = 16.dp, vertical = 12.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp)
    ) {
        if (!state.supportsXwExtensions) {
            Surface(
                shape = RoundedCornerShape(14.dp),
                color = XiaoColors.Amber.copy(alpha = 0.14f),
                modifier = Modifier
                    .fillMaxWidth()
                    .border(1.dp, XiaoColors.Amber.copy(alpha = 0.45f), RoundedCornerShape(14.dp))
            ) {
                Text(
                    text = if (state.isConnected)
                        "Watch settings & alarms sync via XiaoWatch native xw_* commands. Flash the updated Zephyr build to enable two-way remote controls."
                    else
                        "Connect your watch to sync face, theme, alarms, and hardware preferences.",
                    style = MaterialTheme.typography.bodySmall,
                    color = XiaoColors.Amber,
                    modifier = Modifier.padding(12.dp)
                )
            }
        }

        // Watch Style & Hardware Settings
        Card(
            shape = RoundedCornerShape(20.dp),
            colors = CardDefaults.cardColors(containerColor = XiaoColors.Surface),
            modifier = Modifier
                .fillMaxWidth()
                .border(1.dp, XiaoColors.Border, RoundedCornerShape(20.dp))
        ) {
            Column(modifier = Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Icon(Icons.Rounded.Tune, contentDescription = null, tint = XiaoColors.Cyan)
                    Spacer(Modifier.width(8.dp))
                    Text("Watch Style & Settings", style = MaterialTheme.typography.titleMedium)
                }

                Text("Watch Face Gallery", style = MaterialTheme.typography.labelSmall)
                val galleryTemp = if (prefs.lastWeather.isValid) {
                    if (prefs.useMetric) "${prefs.lastWeather.tempK - 273}°"
                    else "${((prefs.lastWeather.tempK - 273.15) * 9 / 5 + 32).roundToInt()}°"
                } else "72°"
                val faceMeta = listOf("Pilot" to "Flieger", "Digital" to "DIN 58", "Orbital" to "Telemetry")
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    faceMeta.forEachIndexed { idx, (name, sub) ->
                        val selected = cfg.watchFace == idx
                        val accentCol = if (cfg.nightRedMode == 2) Color(0xFFFF2828)
                            else XiaoColors.Accents[cfg.accentTheme.coerceIn(0, 4)].first
                        Column(
                            horizontalAlignment = Alignment.CenterHorizontally,
                            modifier = Modifier
                                .weight(1f)
                                .clip(RoundedCornerShape(16.dp))
                                .background(if (selected) accentCol.copy(alpha = 0.14f) else XiaoColors.SurfaceElevated)
                                .border(
                                    width = if (selected) 2.dp else 1.dp,
                                    color = if (selected) accentCol else XiaoColors.Border,
                                    shape = RoundedCornerShape(16.dp)
                                )
                                .clickable { vm.patchWatchConfig(WatchConfigPatch(watchFace = idx)) }
                                .padding(vertical = 10.dp, horizontal = 4.dp)
                        ) {
                            WatchFacePreview(
                                data = WatchFacePreviewData(
                                    faceIndex = idx,
                                    accentTheme = cfg.accentTheme,
                                    nightRedMode = cfg.nightRedMode,
                                    timeFormat12h = cfg.timeFormat12h,
                                    dualTzOffsetH = cfg.dualTzOffsetH,
                                    batteryPct = if (state.batteryPct >= 0) state.batteryPct else 84,
                                    charging = state.charging,
                                    steps = if (steps > 0) steps else 4280,
                                    stepGoal = prefs.dailyStepGoal.coerceAtLeast(1),
                                    bleConnected = state.isConnected,
                                    weatherTempStr = galleryTemp,
                                    weatherCond = prefs.lastWeather.condition.ifBlank { "Clear" }
                                ),
                                sizeDp = 82.dp,
                                showBezel = true,
                                liveTick = true
                            )
                            Spacer(Modifier.height(6.dp))
                            Text(
                                text = name,
                                fontSize = 12.sp,
                                fontWeight = if (selected) FontWeight.Bold else FontWeight.Medium,
                                color = if (selected) accentCol else XiaoColors.TextPrimary
                            )
                            Text(
                                text = sub,
                                fontSize = 10.sp,
                                color = XiaoColors.TextSecondary
                            )
                        }
                    }
                }

                Text("Accent Theme", style = MaterialTheme.typography.labelSmall)
                Row(horizontalArrangement = Arrangement.spacedBy(12.dp), verticalAlignment = Alignment.CenterVertically) {
                    XiaoColors.Accents.forEachIndexed { idx, (color, name) ->
                        val selected = cfg.accentTheme == idx
                        Box(
                            modifier = Modifier
                                .size(if (selected) 36.dp else 30.dp)
                                .clip(CircleShape)
                                .background(color)
                                .border(
                                    width = if (selected) 3.dp else 1.dp,
                                    color = if (selected) Color.White else XiaoColors.Border,
                                    shape = CircleShape
                                )
                                .clickable { vm.patchWatchConfig(WatchConfigPatch(accentTheme = idx)) }
                        )
                    }
                }

                Text("Night Red Mode", style = MaterialTheme.typography.labelSmall)
                FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    listOf("Off", "Auto (22:30-06:30)", "On").forEachIndexed { idx, label ->
                        FilterChip(
                            selected = cfg.nightRedMode == idx,
                            onClick = { vm.patchWatchConfig(WatchConfigPatch(nightRedMode = idx)) },
                            label = { Text(label) }
                        )
                    }
                }

                Text("Desk / Nightstand Mode (On USB)", style = MaterialTheme.typography.labelSmall)
                FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    listOf("Off", "Nightstand", "Always-On").forEachIndexed { idx, label ->
                        FilterChip(
                            selected = cfg.deskMode == idx,
                            onClick = { vm.patchWatchConfig(WatchConfigPatch(deskMode = idx)) },
                            label = { Text(label) }
                        )
                    }
                }

                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Column {
                        Text("Dual Timezone Offset", style = MaterialTheme.typography.bodyMedium)
                        Text(
                            if (cfg.dualTzOffsetH == 0) "Off" else String.format(Locale.US, "%+d hours", cfg.dualTzOffsetH),
                            style = MaterialTheme.typography.bodySmall
                        )
                    }
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        OutlinedButton(onClick = {
                            vm.patchWatchConfig(WatchConfigPatch(dualTzOffsetH = (cfg.dualTzOffsetH - 1).coerceIn(-12, 12)))
                        }) { Text("-") }
                        Spacer(Modifier.width(8.dp))
                        OutlinedButton(onClick = {
                            vm.patchWatchConfig(WatchConfigPatch(dualTzOffsetH = (cfg.dualTzOffsetH + 1).coerceIn(-12, 12)))
                        }) { Text("+") }
                    }
                }

                Text("Brightness", style = MaterialTheme.typography.labelSmall)
                FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    listOf(25, 50, 75, 100).forEach { b ->
                        FilterChip(
                            selected = cfg.brightnessPct == b,
                            onClick = { vm.patchWatchConfig(WatchConfigPatch(brightnessPct = b)) },
                            label = { Text("$b%") }
                        )
                    }
                }

                Text("Screen Timeout", style = MaterialTheme.typography.labelSmall)
                FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    listOf(6 to "6s", 10 to "10s", 15 to "15s", 30 to "30s", 0 to "Always").forEach { (sec, label) ->
                        FilterChip(
                            selected = cfg.sleepTimeoutSec == sec,
                            onClick = { vm.patchWatchConfig(WatchConfigPatch(sleepTimeoutSec = sec)) },
                            label = { Text(label) }
                        )
                    }
                }

                Text("Alert Mode (µSonicSD)", style = MaterialTheme.typography.labelSmall)
                FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    listOf("Both", "Vibe", "Mute").forEachIndexed { idx, label ->
                        FilterChip(
                            selected = cfg.alertMode == idx,
                            onClick = { vm.patchWatchConfig(WatchConfigPatch(alertMode = idx)) },
                            label = { Text(label) }
                        )
                    }
                }

                ToggleRow("12-Hour Clock", cfg.timeFormat12h) {
                    vm.patchWatchConfig(WatchConfigPatch(timeFormat12h = it))
                }
                ToggleRow("Lift-to-Wake", cfg.wristWakeEn) {
                    vm.patchWatchConfig(WatchConfigPatch(wristWakeEn = it))
                }
            }
        }

        // 3-Slot Alarm Manager
        Card(
            shape = RoundedCornerShape(20.dp),
            colors = CardDefaults.cardColors(containerColor = XiaoColors.Surface),
            modifier = Modifier
                .fillMaxWidth()
                .border(1.dp, XiaoColors.Border, RoundedCornerShape(20.dp))
        ) {
            Column(modifier = Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Icon(Icons.Rounded.Alarm, contentDescription = null, tint = XiaoColors.Amber)
                    Spacer(Modifier.width(8.dp))
                    Text("Watch Alarms (3 Slots)", style = MaterialTheme.typography.titleMedium)
                }
                state.alarms.forEach { alm ->
                    AlarmRow(alarm = alm, is12h = cfg.timeFormat12h) { updated ->
                        vm.setWatchAlarm(updated)
                    }
                }
            }
        }

        // Weather Source Card
        Card(
            shape = RoundedCornerShape(20.dp),
            colors = CardDefaults.cardColors(containerColor = XiaoColors.Surface),
            modifier = Modifier
                .fillMaxWidth()
                .border(1.dp, XiaoColors.Border, RoundedCornerShape(20.dp))
        ) {
            Column(modifier = Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Icon(Icons.Rounded.WbSunny, contentDescription = null, tint = XiaoColors.Emerald)
                    Spacer(Modifier.width(8.dp))
                    Text("Built-In Weather (Open-Meteo)", style = MaterialTheme.typography.titleMedium)
                }
                ToggleRow("Use Phone GPS Location", prefs.weatherUseGps) {
                    vm.setWeatherUseGps(it)
                }
                ToggleRow("Use Metric Units (°C)", prefs.useMetric) {
                    vm.setUseMetric(it)
                }
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    OutlinedTextField(
                        value = cityQuery,
                        onValueChange = { cityQuery = it },
                        label = { Text("Manual City") },
                        singleLine = true,
                        modifier = Modifier.weight(1f)
                    )
                    Button(
                        onClick = { vm.searchCities(cityQuery) },
                        colors = ButtonDefaults.buttonColors(containerColor = XiaoColors.Cyan, contentColor = Color(0xFF001C24))
                    ) {
                        Icon(Icons.Rounded.Search, contentDescription = "Search")
                    }
                }
                cityResults.forEach { city ->
                    Surface(
                        shape = RoundedCornerShape(10.dp),
                        color = XiaoColors.SurfaceElevated,
                        modifier = Modifier
                            .fillMaxWidth()
                            .clickable {
                                cityQuery = city.displayLabel
                                vm.selectManualCity(city)
                            }
                    ) {
                        Text(
                            text = city.displayLabel,
                            style = MaterialTheme.typography.bodyMedium,
                            modifier = Modifier.padding(10.dp)
                        )
                    }
                }
                OutlinedButton(
                    onClick = { vm.syncWeatherNow() },
                    modifier = Modifier.fillMaxWidth()
                ) {
                    Text("Fetch & Push Weather Now")
                }
            }
        }

        // Calendar Source Card
        Card(
            shape = RoundedCornerShape(20.dp),
            colors = CardDefaults.cardColors(containerColor = XiaoColors.Surface),
            modifier = Modifier
                .fillMaxWidth()
                .border(1.dp, XiaoColors.Border, RoundedCornerShape(20.dp))
        ) {
            Column(modifier = Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.SpaceBetween
                ) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Icon(Icons.Rounded.CalendarMonth, contentDescription = null, tint = XiaoColors.Ice)
                        Spacer(Modifier.width(8.dp))
                        Text("Calendar Sync (Next 16)", style = MaterialTheme.typography.titleMedium)
                    }
                    TextButton(onClick = { vm.refreshCalendars() }) { Text("Refresh") }
                }
                ToggleRow("Sync All Visible Calendars", prefs.calendarSyncAll) {
                    vm.setCalendarSyncAll(it)
                }
                if (!prefs.calendarSyncAll) {
                    calendars.forEach { cal ->
                        val checked = prefs.selectedCalendarIds.contains(cal.id.toString())
                        Row(
                            modifier = Modifier
                                .fillMaxWidth()
                                .clickable { vm.toggleCalendar(cal.id, !checked) },
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Checkbox(checked = checked, onCheckedChange = { vm.toggleCalendar(cal.id, it) })
                            Column {
                                Text(cal.displayName, style = MaterialTheme.typography.bodyMedium)
                                Text(cal.accountName, style = MaterialTheme.typography.bodySmall)
                            }
                        }
                    }
                }
                OutlinedButton(
                    onClick = { vm.syncCalendarNow() },
                    modifier = Modifier.fillMaxWidth()
                ) {
                    Text("Sync Calendar to Watch")
                }
            }
        }

        // Firmware & GitHub BLE OTA Card
        Card(
            shape = RoundedCornerShape(20.dp),
            colors = CardDefaults.cardColors(containerColor = XiaoColors.Surface),
            modifier = Modifier
                .fillMaxWidth()
                .border(1.dp, XiaoColors.Border, RoundedCornerShape(20.dp))
        ) {
            Column(modifier = Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.SpaceBetween
                ) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Icon(Icons.Rounded.SystemUpdate, contentDescription = null, tint = XiaoColors.Cyan)
                        Spacer(Modifier.width(8.dp))
                        Text("Firmware & BLE OTA", style = MaterialTheme.typography.titleMedium)
                    }
                    TextButton(onClick = { vm.checkFirmwareUpdate() }) {
                        Text(if (otaState.stage == OtaStage.CHECKING) "Checking…" else "Check GitHub")
                    }
                }
                Text(
                    text = "Installed: ${state.xwVersion.ifBlank { if (state.isConnected) "pre-v2.1.0 (USB flash needed once)" else "Offline" }}" +
                        formatCheckedAgo(otaState.checkedAtMs),
                    style = MaterialTheme.typography.bodySmall
                )
                otaState.latestRelease?.let { rel ->
                    Text(
                        text = "GitHub Latest: ${rel.tagName} (${rel.publishedAt.ifBlank { "release" }})" +
                            if (rel.hasOtaAsset) " • ${rel.otaZipName}" else " • no .zip asset yet",
                        style = MaterialTheme.typography.bodySmall
                    )
                }
                if (otaState.statusMessage.isNotBlank()) {
                    Text(otaState.statusMessage, style = MaterialTheme.typography.bodySmall, color = XiaoColors.Cyan)
                }
                if (otaState.errorMessage.isNotBlank()) {
                    Text(otaState.errorMessage, style = MaterialTheme.typography.bodySmall, color = XiaoColors.Crimson)
                }

                if (otaState.isActive) {
                    if (otaState.stage == OtaStage.DOWNLOADING || otaState.stage == OtaStage.FLASHING) {
                        val pct = if (otaState.stage == OtaStage.DOWNLOADING) otaState.downloadPct else otaState.flashPct
                        LinearProgressIndicator(
                            progress = { (pct / 100f).coerceIn(0f, 1f) },
                            modifier = Modifier.fillMaxWidth().height(7.dp),
                            color = XiaoColors.Cyan,
                            trackColor = XiaoColors.SurfaceElevated
                        )
                    } else {
                        LinearProgressIndicator(
                            modifier = Modifier.fillMaxWidth().height(7.dp),
                            color = XiaoColors.Cyan,
                            trackColor = XiaoColors.SurfaceElevated
                        )
                    }
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(8.dp)
                    ) {
                        if (!otaState.overlayVisible) {
                            Button(
                                onClick = { vm.showOtaOverlay() },
                                modifier = Modifier.weight(1f),
                                colors = ButtonDefaults.buttonColors(containerColor = XiaoColors.Cyan, contentColor = Color(0xFF001C24))
                            ) {
                                Text("View Progress")
                            }
                        }
                        if (otaState.stage != OtaStage.VALIDATING && otaState.stage != OtaStage.RECONNECTING) {
                            OutlinedButton(onClick = { vm.abortOtaUpdate() }, modifier = Modifier.weight(1f)) {
                                Text("Cancel OTA")
                            }
                        }
                    }
                } else {
                    val rel = otaState.latestRelease
                    if (rel != null && rel.hasOtaAsset) {
                        Button(
                            onClick = { showOtaConfirm = true },
                            modifier = Modifier.fillMaxWidth(),
                            colors = ButtonDefaults.buttonColors(containerColor = XiaoColors.Cyan, contentColor = Color(0xFF001C24))
                        ) {
                            Text(
                                when {
                                    !state.isConnected -> "Flash / Recover ${rel.tagName} (AdaDFU)"
                                    otaState.stage == OtaStage.UPDATE_AVAILABLE -> "Download & Push ${rel.tagName} Over BLE"
                                    else -> "Re-flash ${rel.tagName} Over BLE"
                                }
                            )
                        }
                    }
                }
            }
        }

        // Companion App OTA (GitHub Releases APK) Card
        Card(
            shape = RoundedCornerShape(20.dp),
            colors = CardDefaults.cardColors(containerColor = XiaoColors.Surface),
            modifier = Modifier
                .fillMaxWidth()
                .border(1.dp, XiaoColors.Border, RoundedCornerShape(20.dp))
        ) {
            Column(modifier = Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.SpaceBetween
                ) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Icon(Icons.Rounded.InstallMobile, contentDescription = null, tint = XiaoColors.Emerald)
                        Spacer(Modifier.width(8.dp))
                        Text("Companion App OTA", style = MaterialTheme.typography.titleMedium)
                    }
                    TextButton(
                        enabled = !appUpdateState.isBusy,
                        onClick = { vm.checkAppUpdate() }
                    ) {
                        Text(if (appUpdateState.stage == AppUpdateStage.CHECKING) "Checking…" else "Check GitHub")
                    }
                }
                Text(
                    text = "Installed: v${appUpdateState.installedVersion} (${appUpdateState.installedVersionCode})" +
                        formatCheckedAgo(appUpdateState.checkedAtMs),
                    style = MaterialTheme.typography.bodySmall
                )
                appUpdateState.latestRelease?.let { rel ->
                    val sizeMb = if (rel.apkSize > 0L) {
                        String.format(Locale.US, " • %.1f MB", rel.apkSize / (1024.0 * 1024.0))
                    } else ""
                    Text(
                        text = "GitHub Latest: v${rel.apkVersion} (${rel.publishedAt.ifBlank { "release" }})$sizeMb",
                        style = MaterialTheme.typography.bodySmall
                    )
                    val notesSnippet = rel.notes.lineSequence().filter { it.isNotBlank() }.take(3).joinToString("\n")
                    if (notesSnippet.isNotBlank()) {
                        Text(
                            text = notesSnippet,
                            style = MaterialTheme.typography.bodySmall,
                            color = XiaoColors.TextSecondary
                        )
                    }
                }
                if (appUpdateState.statusMessage.isNotBlank()) {
                    Text(appUpdateState.statusMessage, style = MaterialTheme.typography.bodySmall, color = XiaoColors.Emerald)
                }
                if (appUpdateState.errorMessage.isNotBlank()) {
                    Text(appUpdateState.errorMessage, style = MaterialTheme.typography.bodySmall, color = XiaoColors.Crimson)
                }

                if (appUpdateState.stage == AppUpdateStage.DOWNLOADING) {
                    LinearProgressIndicator(
                        progress = { (appUpdateState.downloadPct / 100f).coerceIn(0f, 1f) },
                        modifier = Modifier.fillMaxWidth().height(7.dp),
                        color = XiaoColors.Emerald,
                        trackColor = XiaoColors.SurfaceElevated
                    )
                } else {
                    val rel = appUpdateState.latestRelease
                    when (appUpdateState.stage) {
                        AppUpdateStage.UPDATE_AVAILABLE -> {
                            if (rel != null && rel.hasApkAsset) {
                                Button(
                                    onClick = { vm.downloadAndInstallAppUpdate(rel) },
                                    modifier = Modifier.fillMaxWidth(),
                                    colors = ButtonDefaults.buttonColors(containerColor = XiaoColors.Emerald, contentColor = Color(0xFF001C12))
                                ) {
                                    Text("Download & Install v${rel.apkVersion}")
                                }
                            }
                        }
                        AppUpdateStage.NEEDS_INSTALL_PERMISSION -> {
                            Button(
                                onClick = { vm.openAppInstallSettings() },
                                modifier = Modifier.fillMaxWidth(),
                                colors = ButtonDefaults.buttonColors(containerColor = XiaoColors.Emerald, contentColor = Color(0xFF001C12))
                            ) {
                                Text("Allow App Installs")
                            }
                        }
                        AppUpdateStage.READY_TO_INSTALL -> {
                            Button(
                                onClick = { vm.installDownloadedAppUpdate() },
                                modifier = Modifier.fillMaxWidth(),
                                colors = ButtonDefaults.buttonColors(containerColor = XiaoColors.Emerald, contentColor = Color(0xFF001C12))
                            ) {
                                Text("Install Downloaded APK")
                            }
                        }
                        AppUpdateStage.UP_TO_DATE -> {
                            if (rel != null && rel.hasApkAsset) {
                                OutlinedButton(
                                    onClick = { vm.downloadAndInstallAppUpdate(rel) },
                                    modifier = Modifier.fillMaxWidth()
                                ) {
                                    Text("Re-install v${rel.apkVersion}")
                                }
                            }
                        }
                        else -> Unit
                    }
                }
            }
        }
    }

    if (showOtaConfirm) {
        val rel = otaState.latestRelease
        if (rel != null) {
            AlertDialog(
                onDismissRequest = { showOtaConfirm = false },
                containerColor = XiaoColors.Surface,
                title = { Text("Update Watch to ${rel.tagName}?") },
                text = {
                    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Text(
                            "Downloads ${rel.otaZipName} from GitHub Releases, reboots XiaoWatch into BLE AdaDFU mode, and flashes wirelessly.",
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
                    ) { Text("Download & Push") }
                },
                dismissButton = {
                    TextButton(onClick = { showOtaConfirm = false }) { Text("Cancel") }
                }
            )
        }
    }
}

@Composable
private fun AlarmRow(alarm: WatchAlarm, is12h: Boolean, onChange: (WatchAlarm) -> Unit) {
    val label = if (is12h) {
        val h12 = when {
            alarm.hour == 0 -> 12
            alarm.hour > 12 -> alarm.hour - 12
            else -> alarm.hour
        }
        val amPm = if (alarm.hour >= 12) "PM" else "AM"
        String.format(Locale.US, "%d:%02d %s", h12, alarm.minute, amPm)
    } else {
        String.format(Locale.US, "%02d:%02d", alarm.hour, alarm.minute)
    }

    Surface(
        shape = RoundedCornerShape(14.dp),
        color = XiaoColors.SurfaceElevated,
        modifier = Modifier.fillMaxWidth()
    ) {
        Column(modifier = Modifier.padding(12.dp)) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween
            ) {
                Column {
                    Text("Alarm ${alarm.index + 1}", style = MaterialTheme.typography.labelSmall)
                    Text(label, fontWeight = FontWeight.Bold, style = MaterialTheme.typography.titleMedium)
                }
                Switch(
                    checked = alarm.enabled,
                    onCheckedChange = { onChange(alarm.copy(enabled = it)) }
                )
            }
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                TextButton(onClick = { onChange(alarm.copy(hour = (alarm.hour + 23) % 24)) }) { Text("-1h") }
                TextButton(onClick = { onChange(alarm.copy(hour = (alarm.hour + 1) % 24)) }) { Text("+1h") }
                TextButton(onClick = { onChange(alarm.copy(minute = (alarm.minute + 55) % 60)) }) { Text("-5m") }
                TextButton(onClick = { onChange(alarm.copy(minute = (alarm.minute + 5) % 60)) }) { Text("+5m") }
                Spacer(Modifier.weight(1f))
                FilterChip(
                    selected = alarm.repeatDaily,
                    onClick = { onChange(alarm.copy(repeatDaily = !alarm.repeatDaily)) },
                    label = { Text(if (alarm.repeatDaily) "Daily" else "Once") }
                )
            }
        }
    }
}

@Composable
private fun ToggleRow(label: String, checked: Boolean, onToggle: (Boolean) -> Unit) {
    Row(
        modifier = Modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween
    ) {
        Text(label, style = MaterialTheme.typography.bodyMedium)
        Switch(checked = checked, onCheckedChange = onToggle)
    }
}

private fun formatCheckedAgo(checkedAtMs: Long): String {
    if (checkedAtMs <= 0L) return ""
    val mins = ((System.currentTimeMillis() - checkedAtMs).coerceAtLeast(0L)) / 60_000L
    return when {
        mins < 1L -> " • Checked just now"
        mins < 60L -> " • Checked ${mins}m ago"
        else -> " • Checked ${mins / 60L}h ago"
    }
}
