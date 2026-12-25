package com.xiaowatch.companion.ui

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.DirectionsWalk
import androidx.compose.material.icons.rounded.Favorite
import androidx.compose.material.icons.rounded.Sync
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.xiaowatch.companion.ui.theme.XiaoColors
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

@Composable
fun HealthScreen(vm: MainViewModel) {
    val state by vm.liveState.collectAsState()
    val prefs by vm.prefs.collectAsState()
    val steps by vm.todaySteps.collectAsState()
    val hourly by vm.hourlySteps.collectAsState()
    val daily by vm.dailySummaries.collectAsState()
    val hr by vm.latestHeartRate.collectAsState()

    val goal = prefs.dailyStepGoal.coerceAtLeast(1)
    val progress = (steps.toFloat() / goal).coerceIn(0f, 1f)
    val estMiles = steps * 0.00047

    val hourlyMap = IntArray(24)
    hourly.forEach { if (it.hourOfDay in 0..23) hourlyMap[it.hourOfDay] = it.totalSteps }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(horizontal = 16.dp, vertical = 12.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp)
    ) {
        // Daily Steps Hero
        Card(
            shape = RoundedCornerShape(20.dp),
            colors = CardDefaults.cardColors(containerColor = XiaoColors.Surface),
            modifier = Modifier
                .fillMaxWidth()
                .border(1.dp, XiaoColors.Border, RoundedCornerShape(20.dp))
        ) {
            Column(modifier = Modifier.padding(18.dp)) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Icon(Icons.AutoMirrored.Rounded.DirectionsWalk, contentDescription = null, tint = XiaoColors.Emerald)
                        Spacer(Modifier.width(8.dp))
                        Text("Activity", style = MaterialTheme.typography.titleMedium)
                    }
                    Text(
                        String.format(Locale.US, "%.2f mi", estMiles),
                        style = MaterialTheme.typography.bodySmall
                    )
                }
                Spacer(Modifier.height(10.dp))
                Text(
                    text = "%,d steps".format(steps),
                    style = MaterialTheme.typography.headlineLarge
                )
                Spacer(Modifier.height(8.dp))
                LinearProgressIndicator(
                    progress = { progress },
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(8.dp),
                    color = XiaoColors.Emerald,
                    trackColor = XiaoColors.SurfaceElevated
                )
                Spacer(Modifier.height(6.dp))
                Text(
                    text = "Goal: %,d  •  %d%% complete".format(goal, (progress * 100).toInt()),
                    style = MaterialTheme.typography.bodySmall
                )
                Spacer(Modifier.height(12.dp))
                Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    Button(
                        onClick = { vm.requestActFetch(since24h = false) },
                        modifier = Modifier.weight(1f),
                        colors = ButtonDefaults.buttonColors(containerColor = XiaoColors.Emerald, contentColor = Color(0xFF001C0C))
                    ) {
                        Icon(Icons.Rounded.Sync, contentDescription = null, modifier = Modifier.size(16.dp))
                        Spacer(Modifier.width(6.dp))
                        Text(if (state.actFetchActive) "Syncing (${state.actFetchBucketsReceived})" else "Sync History")
                    }
                    OutlinedButton(
                        onClick = { vm.requestActFetch(since24h = true) },
                        modifier = Modifier.weight(1f)
                    ) {
                        Text("Re-pull 24h")
                    }
                }
            }
        }

        // 24-Hour Step Chart
        Card(
            shape = RoundedCornerShape(18.dp),
            colors = CardDefaults.cardColors(containerColor = XiaoColors.Surface),
            modifier = Modifier
                .fillMaxWidth()
                .border(1.dp, XiaoColors.Border, RoundedCornerShape(18.dp))
        ) {
            Column(modifier = Modifier.padding(16.dp)) {
                Text("Hourly Steps (Today)", style = MaterialTheme.typography.titleMedium)
                Spacer(Modifier.height(12.dp))
                val maxVal = (hourlyMap.maxOrNull() ?: 0).coerceAtLeast(100)
                Canvas(
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(130.dp)
                ) {
                    val gap = 3.dp.toPx()
                    val barW = ((size.width - gap * 23) / 24f).coerceAtLeast(2f)
                    for (h in 0..23) {
                        val frac = hourlyMap[h].toFloat() / maxVal
                        val bh = (size.height * frac).coerceAtLeast(if (hourlyMap[h] > 0) 4f else 2f)
                        val x = h * (barW + gap)
                        drawRoundRect(
                            color = if (hourlyMap[h] > 0) XiaoColors.Emerald else XiaoColors.SurfaceElevated,
                            topLeft = Offset(x, size.height - bh),
                            size = Size(barW, bh),
                            cornerRadius = CornerRadius(3f, 3f)
                        )
                    }
                }
                Spacer(Modifier.height(6.dp))
                Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    Text("12 AM", style = MaterialTheme.typography.labelSmall)
                    Text("6 AM", style = MaterialTheme.typography.labelSmall)
                    Text("12 PM", style = MaterialTheme.typography.labelSmall)
                    Text("6 PM", style = MaterialTheme.typography.labelSmall)
                    Text("11 PM", style = MaterialTheme.typography.labelSmall)
                }
            }
        }

        // 7-Day History Card
        Card(
            shape = RoundedCornerShape(18.dp),
            colors = CardDefaults.cardColors(containerColor = XiaoColors.Surface),
            modifier = Modifier
                .fillMaxWidth()
                .border(1.dp, XiaoColors.Border, RoundedCornerShape(18.dp))
        ) {
            Column(modifier = Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text("7-Day Summary", style = MaterialTheme.typography.titleMedium)
                if (daily.isEmpty()) {
                    Text(
                        "No stored history yet. Tap Sync History while connected to pull 10-minute buckets from your watch.",
                        style = MaterialTheme.typography.bodySmall
                    )
                } else {
                    daily.reversed().forEach { day ->
                        val frac = (day.totalSteps.toFloat() / goal).coerceIn(0f, 1f)
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.SpaceBetween
                        ) {
                            Text(day.dateIso, style = MaterialTheme.typography.bodySmall, modifier = Modifier.width(86.dp))
                            LinearProgressIndicator(
                                progress = { frac },
                                modifier = Modifier
                                    .weight(1f)
                                    .height(7.dp)
                                    .padding(horizontal = 8.dp),
                                color = XiaoColors.Cyan,
                                trackColor = XiaoColors.SurfaceElevated
                            )
                            Text(
                                "%,d".format(day.totalSteps),
                                style = MaterialTheme.typography.bodyMedium,
                                fontWeight = FontWeight.SemiBold
                            )
                        }
                    }
                }
            }
        }

        // MAX30102 Heart Rate & SpO2 Readiness Card
        Card(
            shape = RoundedCornerShape(18.dp),
            colors = CardDefaults.cardColors(containerColor = XiaoColors.Surface),
            modifier = Modifier
                .fillMaxWidth()
                .border(1.dp, XiaoColors.Border, RoundedCornerShape(18.dp))
        ) {
            Column(modifier = Modifier.padding(16.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Icon(Icons.Rounded.Favorite, contentDescription = null, tint = XiaoColors.Crimson)
                    Spacer(Modifier.width(8.dp))
                    Text("Heart Rate & SpO2 (MAX30102)", style = MaterialTheme.typography.titleMedium)
                }
                Spacer(Modifier.height(10.dp))
                val bpm = if (state.latestHrm > 0) state.latestHrm else (hr?.bpm ?: 0)
                if (bpm > 0) {
                    Text("$bpm BPM", fontSize = 28.sp, fontWeight = FontWeight.Bold, color = XiaoColors.TextPrimary)
                    hr?.let {
                        val ts = SimpleDateFormat("MMM d, h:mm a", Locale.getDefault()).format(Date(it.timestampMs))
                        Text("Last sample: $ts", style = MaterialTheme.typography.bodySmall)
                    }
                } else {
                    Text("Sensor Pipeline Ready", fontWeight = FontWeight.SemiBold, color = XiaoColors.TextPrimary)
                    Spacer(Modifier.height(4.dp))
                    Text(
                        "As soon as your MAX30102 optical pod firmware streams non-zero \"hrm\" values in act/actfetch packets, live BPM and resting trends appear here automatically.",
                        style = MaterialTheme.typography.bodySmall
                    )
                }
            }
        }
    }
}
