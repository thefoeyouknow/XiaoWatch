package com.xiaowatch.companion.ui

import androidx.compose.animation.AnimatedVisibility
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
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.ArrowBack
import androidx.compose.material.icons.rounded.ExpandLess
import androidx.compose.material.icons.rounded.ExpandMore
import androidx.compose.material.icons.rounded.Search
import androidx.compose.material.icons.rounded.Warning
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.xiaowatch.companion.ui.theme.XiaoColors

private data class GuideItem(
    val id: String,
    val category: String,
    val title: String,
    val summary: String,
    val bullets: List<String>,
    val warning: String? = null
)

private val GuideCategories = listOf(
    "All",
    "Gestures & UI",
    "Faces & Apps",
    "Companion & OTA",
    "Hardware",
    "Troubleshooting"
)

private val GuideSections = listOf(
    GuideItem(
        id = "nav",
        category = "Gestures & UI",
        title = "5-Panel Navigation & Waking",
        summary = "Swipe in any direction from the watch face to jump straight into core views.",
        bullets = listOf(
            "Center: Watch Faces — Pilot, Digital, and Orbital (change in on-watch Faces & Style or the Controls tab).",
            "Swipe Up: Activity — Today | 24H | 7D step goal & bar charts (microSD /DAILY.CSV).",
            "Swipe Down: Notifications — paged cards with app-colored accents and dismiss actions.",
            "Swipe Left: App Launcher — curved wheel with 10 lazy-loaded applets.",
            "Swipe Right: Settings & Power — toggle Config | Power via vertical swipe (timeout, brightness, 12H/24H, Wake, BLE, DFU).",
            "Custom Wrist-Wake Calibration: In Settings, long-press Wake to run the 2-rep guided calibration saved to NVS.",
            "Night Dim: Smooth PWM fade ramps, 2 s pre-sleep dim warning, and 25% cap between 22:30–06:30."
        )
    ),
    GuideItem(
        id = "faces",
        category = "Faces & Apps",
        title = "Watch Faces, Themes & Complications",
        summary = "Customize Pilot, Digital, and Orbital live from the Controls tab or on-watch Faces & Style.",
        bullets = listOf(
            "Pilot: Classic Flieger sword hands with Super-LumiNova inlay, 12 o'clock triangle, framed date, and weather tag.",
            "Digital: Bold 58 px tabular DIN time with seconds arc, calendar pill, steps bar, and BLE/battery pills.",
            "Orbital: 3 live concentric telemetry arcs (steps, battery, seconds) with faceted Dauphine hands.",
            "5 Accent Themes: Cyan, Amber, Emerald, Crimson, and Ice (stored in NVS).",
            "Night Red Mode: Off | Auto (22:30–06:30) | On shifts faces and pills to monochrome dark-red night vision.",
            "Dual Timezone: -12h to +12h secondary clock readout right on the dial.",
            "Tappable Complications: Weather → Weather applet; Date/Calendar → Calendar; Steps → Activity; Battery → Power (long-press toggles % vs icon); Now Playing → Media."
        )
    ),
    GuideItem(
        id = "apps",
        category = "Faces & Apps",
        title = "10 Built-In Applets & microSD Files",
        summary = "Everything runs offline on Zephyr RTOS with optional FAT32 microSD storage.",
        bullets = listOf(
            "1. Weather — live meteocon, temp (tap to toggle F/C), Hi/Lo, humidity, rain chance, wind.",
            "2. Alarms — 3 NVS-persisted alarms with inline HH:MM editor, +5m snooze, and pulsing modal.",
            "3. Timer — Stopwatch (MM:SS.d + lap) & Countdown (1/3/5/10/15m) that survives sleep and wakes on expiry.",
            "4. Calendar — Outlook 365-style Day | Wk | Mo views. Swipe up/down inside Calendar to cycle views.",
            "5. Media — Play/Pause, Prev/Next, and Volume controls.",
            "6. Find Phone — rings your Pixel 10a at alarm volume over BLE.",
            "7. Faces & Style — face picker, 5 accent themes, Night Red, and Dual TZ.",
            "8. Slot & Haptics — switch SD + USB vs µSonicSD mode and test chime/vibe patterns.",
            "9. Photos — /PHOTOS/ 240×240 raw RGB565 images (convert with scripts/img_to_watch.py).",
            "10. Notes — /NOTES.TXT pocket reference cards. Also logs /HEALTH.CSV, /DAILY.CSV, and /WATCH.LOG."
        )
    ),
    GuideItem(
        id = "companion",
        category = "Companion & OTA",
        title = "Android Companion App & BLE OTA",
        summary = "Full Gadgetbridge replacement with native weather, calendar, room health DB, and wireless firmware updates.",
        bullets = listOf(
            "Permissions Checklist (Alerts tab): Grant Bluetooth/Runtime, Notification Access (alerts + media), and Unrestricted Background Battery for rock-solid Pixel 10a reconnects.",
            "Built-In Open-Meteo Weather: Uses GPS or manual city search (°F/°C) — no Breezy Weather required.",
            "Native Calendar Sync: Reads CalendarContract directly (next 16 events) with exact UTC midnight all-day handling.",
            "GitHub Diff Check & Wireless BLE OTA: App auto-checks thefoeyouknow/XiaoWatch releases when connected to v2.1.0+ watches, asks confirmation, sends xw_ota (0xA8 → AdaDFU), and flashes xiaowatch_ota.zip via Nordic DFU.",
            "In-App Companion App OTA: App also checks GitHub Releases automatically for newer signed xiaowatch-companion.apk builds and installs updates in-place from the Watch or Controls tab.",
            "100% Gadgetbridge Compatible: You can still pair with Gadgetbridge anytime; xw_* commands are strictly additive and never send unsolicited traffic."
        )
    ),
    GuideItem(
        id = "hardware",
        category = "Hardware",
        title = "Assembly Checks, BOM & Printing",
        summary = "Core parts: XIAO nRF52840 Sense, Round Display Rev 1.1+, 3.7V LiPo (JST 1.25mm), 20 mm strap, 3 × M2 × 10 mm screws.",
        bullets = listOf(
            "XIAO Orientation: USB-C port MUST face outward toward the 3 o'clock cutout.",
            "Rev 1.1+ DIP Switches: Set BOTH KE (backlight D6) and BAT (voltage A0) switches ON.",
            "3D Printing (Bambu P1S): Case prints rear-down (Z=0) with zero lug supports (slim tree supports only under internal PCB shelf). Back cover prints wrist-down with optical pod flat on the PEI plate. Use cad/bambu_studio/ presets for low-gloss PETG or 99.5% shrink-comp ABS.",
            "MAX30102 HR Pod Back: Seat bare PCB edges dead-flat, component side down behind the 0.40 mm solid LDO skin. Keep outer M2 counterbores chamfered and flush.",
            "Splash Care: NOT waterproof out of the box. T-7000 or RTV silicone around the bezel & back groove helps casual splashes only — never submerge."
        ),
        warning = "CRITICAL: Double-check LiPo JST 1.25 mm +/- polarity before plugging in (red/black varies by vendor!). Also flip the Round Display's tiny side power switch ON BEFORE sliding into the case to avoid snapping the switch nub."
    ),
    GuideItem(
        id = "usonic",
        category = "Hardware",
        title = "µSonicSD Audio & Haptics Add-On",
        summary = "Drop-in microSD-slot carrier PCB adding Class-D speaker amp and coin vibration motor without adding thickness.",
        bullets = listOf(
            "Toggle between SD + USB Mass Storage and µSonicSD inside the watch's Slot & Haptics applet (reboots cleanly to re-mux D2/D9/NFC1).",
            "Alert Modes: Both (Haptic + Audio), Vibe Only, or Silent — adjustable on-watch or from the Controls tab.",
            "Without µSonicSD installed, alarms and timers fall back to pulsing full-screen visual modals."
        )
    ),
    GuideItem(
        id = "troubleshooting",
        category = "Troubleshooting",
        title = "Troubleshooting Quick Reference",
        summary = "Instant fixes for the most common hardware, BLE, and flashing snags.",
        bullets = listOf(
            "Blank screen after flashing → Side power switch is OFF, or Rev 1.1+ backlight (D6) DIP switch is OFF.",
            "XIAO-SENSE drive won't appear → Use a data-capable USB-C cable and double-tap Reset briskly (or hold DFU in Settings).",
            "Battery % stuck at 0% → Confirm the BAT (A0) DIP switch on the back of the Round Display is toggled ON.",
            "Notifications missing → Enable Notification Access & Unrestricted Battery in the Alerts tab checklist.",
            "Watch won't reconnect → Use Android Companion Pairing on the Watch tab scanner sheet and keep BT on.",
            "Watch gets warm on battery plug-in → UNPLUG IMMEDIATELY! Reversed LiPo JST polarity — swap red/black pins.",
            "Wrist-wake too sensitive/reluctant → Long-press Wake in watch Settings to run the 2-rep calibration.",
            "BLE OTA bootloader not found → Confirm watch is on v2.1.0+ firmware (one-time USB flash enables xw_ota)."
        ),
        warning = "If a BLE OTA transfer ever drops halfway, the watch stays safely in bootloader mode — retry over BLE or double-tap Reset over USB to drag-and-drop zephyr.uf2."
    )
)

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun GuideScreen(onBack: () -> Unit) {
    var query by remember { mutableStateOf("") }
    var selectedCategory by remember { mutableStateOf("All") }
    var expandedIds by remember { mutableStateOf(setOf("nav", "companion")) }

    val filtered = remember(query, selectedCategory) {
        GuideSections.filter { item ->
            val catOk = selectedCategory == "All" || item.category == selectedCategory
            val q = query.trim()
            val qOk = q.isEmpty() ||
                item.title.contains(q, ignoreCase = true) ||
                item.summary.contains(q, ignoreCase = true) ||
                item.bullets.any { it.contains(q, ignoreCase = true) } ||
                (item.warning?.contains(q, ignoreCase = true) == true)
            catOk && qOk
        }
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .padding(horizontal = 16.dp, vertical = 8.dp)
    ) {
        // Header row
        Row(
            verticalAlignment = Alignment.CenterVertically,
            modifier = Modifier.fillMaxWidth()
        ) {
            IconButton(onClick = onBack) {
                Icon(
                    imageVector = Icons.AutoMirrored.Rounded.ArrowBack,
                    contentDescription = "Back",
                    tint = XiaoColors.TextPrimary
                )
            }
            Spacer(Modifier.width(4.dp))
            Column {
                Text("XiaoWatch User Guide", style = MaterialTheme.typography.headlineSmall)
                Text("Gestures, companion app, assembly & troubleshooting", style = MaterialTheme.typography.bodySmall)
            }
        }

        Spacer(Modifier.height(10.dp))

        OutlinedTextField(
            value = query,
            onValueChange = { query = it },
            leadingIcon = { Icon(Icons.Rounded.Search, contentDescription = null) },
            placeholder = { Text("Search guide (e.g. DIP, OTA, Calendar)…") },
            singleLine = true,
            modifier = Modifier.fillMaxWidth()
        )

        Spacer(Modifier.height(8.dp))

        FlowRow(
            horizontalArrangement = Arrangement.spacedBy(6.dp),
            verticalArrangement = Arrangement.spacedBy(2.dp)
        ) {
            GuideCategories.forEach { cat ->
                FilterChip(
                    selected = selectedCategory == cat,
                    onClick = { selectedCategory = cat },
                    label = { Text(cat, fontSize = 11.sp) }
                )
            }
        }

        Spacer(Modifier.height(8.dp))

        LazyColumn(
            modifier = Modifier.fillMaxSize(),
            verticalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            // Visual 5-Panel Navigation Cross Diagram
            if (query.isBlank() && (selectedCategory == "All" || selectedCategory == "Gestures & UI")) {
                item {
                    NavCrossDiagramCard()
                }
            }

            items(filtered, key = { it.id }) { section ->
                val expanded = expandedIds.contains(section.id) || query.isNotBlank()
                Card(
                    shape = RoundedCornerShape(18.dp),
                    colors = CardDefaults.cardColors(containerColor = XiaoColors.Surface),
                    modifier = Modifier
                        .fillMaxWidth()
                        .border(1.dp, XiaoColors.Border, RoundedCornerShape(18.dp))
                        .clickable {
                            expandedIds = if (expandedIds.contains(section.id)) {
                                expandedIds - section.id
                            } else {
                                expandedIds + section.id
                            }
                        }
                ) {
                    Column(modifier = Modifier.padding(14.dp)) {
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.SpaceBetween
                        ) {
                            Column(modifier = Modifier.weight(1f)) {
                                Text(
                                    section.category.uppercase(),
                                    fontSize = 10.sp,
                                    fontWeight = FontWeight.Bold,
                                    color = XiaoColors.Cyan
                                )
                                Text(section.title, style = MaterialTheme.typography.titleMedium)
                            }
                            Icon(
                                imageVector = if (expanded) Icons.Rounded.ExpandLess else Icons.Rounded.ExpandMore,
                                contentDescription = if (expanded) "Collapse" else "Expand",
                                tint = XiaoColors.TextSecondary
                            )
                        }
                        Spacer(Modifier.height(4.dp))
                        Text(section.summary, style = MaterialTheme.typography.bodySmall)

                        AnimatedVisibility(visible = expanded) {
                            Column(
                                modifier = Modifier.padding(top = 10.dp),
                                verticalArrangement = Arrangement.spacedBy(6.dp)
                            ) {
                                section.warning?.let { warn ->
                                    Surface(
                                        shape = RoundedCornerShape(12.dp),
                                        color = XiaoColors.Amber.copy(alpha = 0.14f),
                                        modifier = Modifier
                                            .fillMaxWidth()
                                            .border(1.dp, XiaoColors.Amber.copy(alpha = 0.5f), RoundedCornerShape(12.dp))
                                    ) {
                                        Row(
                                            modifier = Modifier.padding(10.dp),
                                            verticalAlignment = Alignment.Top
                                        ) {
                                            Icon(
                                                Icons.Rounded.Warning,
                                                contentDescription = null,
                                                tint = XiaoColors.Amber,
                                                modifier = Modifier.size(18.dp)
                                            )
                                            Spacer(Modifier.width(8.dp))
                                            Text(warn, style = MaterialTheme.typography.bodySmall, color = XiaoColors.Amber)
                                        }
                                    }
                                }
                                section.bullets.forEach { b ->
                                    Row(verticalAlignment = Alignment.Top) {
                                        Text("• ", color = XiaoColors.Cyan, fontWeight = FontWeight.Bold, fontSize = 13.sp)
                                        Text(b, style = MaterialTheme.typography.bodyMedium, color = XiaoColors.TextPrimary)
                                    }
                                }
                            }
                        }
                    }
                }
            }
            item { Spacer(Modifier.height(16.dp)) }
        }
    }
}

@Composable
private fun NavCrossDiagramCard() {
    Card(
        shape = RoundedCornerShape(18.dp),
        colors = CardDefaults.cardColors(containerColor = XiaoColors.Surface),
        modifier = Modifier
            .fillMaxWidth()
            .border(1.dp, XiaoColors.Border, RoundedCornerShape(18.dp))
    ) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .padding(14.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(6.dp)
        ) {
            Text("5-Panel Navigation Cross", style = MaterialTheme.typography.titleMedium)
            CrossCell("▲ UP\nActivity", XiaoColors.Emerald, Modifier.width(104.dp))
            Row(
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                CrossCell("◀ LEFT\n10 Apps", XiaoColors.Amber, Modifier.width(96.dp))
                Box(
                    contentAlignment = Alignment.Center,
                    modifier = Modifier
                        .size(86.dp)
                        .clip(RoundedCornerShape(43.dp))
                        .background(XiaoColors.Cyan.copy(alpha = 0.16f))
                        .border(2.dp, XiaoColors.Cyan, RoundedCornerShape(43.dp))
                ) {
                    Text(
                        "WATCH\nFACE",
                        fontSize = 11.sp,
                        fontWeight = FontWeight.Bold,
                        color = XiaoColors.Cyan,
                        textAlign = TextAlign.Center
                    )
                }
                CrossCell("RIGHT ▶\nSettings", XiaoColors.Ice, Modifier.width(96.dp))
            }
            CrossCell("▼ DOWN\nAlerts", XiaoColors.Crimson, Modifier.width(104.dp))
        }
    }
}

@Composable
private fun CrossCell(text: String, accent: Color, modifier: Modifier = Modifier) {
    Box(
        contentAlignment = Alignment.Center,
        modifier = modifier
            .clip(RoundedCornerShape(12.dp))
            .background(accent.copy(alpha = 0.12f))
            .border(1.dp, accent.copy(alpha = 0.45f), RoundedCornerShape(12.dp))
            .padding(vertical = 8.dp, horizontal = 6.dp)
    ) {
        Text(
            text = text,
            fontSize = 11.sp,
            fontWeight = FontWeight.SemiBold,
            color = accent,
            textAlign = TextAlign.Center
        )
    }
}
