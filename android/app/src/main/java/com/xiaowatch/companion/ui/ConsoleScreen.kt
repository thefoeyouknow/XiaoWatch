package com.xiaowatch.companion.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.Send
import androidx.compose.material3.AssistChip
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.xiaowatch.companion.protocol.WatchProtocol
import com.xiaowatch.companion.ui.theme.XiaoColors

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun ConsoleScreen(vm: MainViewModel) {
    val state by vm.liveState.collectAsState()
    val entries by vm.console.collectAsState()
    var rawCmd by remember { mutableStateOf("") }
    val listState = rememberLazyListState()

    LaunchedEffect(entries.size) {
        if (entries.isNotEmpty()) {
            listState.animateScrollToItem(entries.lastIndex)
        }
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .padding(horizontal = 16.dp, vertical = 12.dp),
        verticalArrangement = Arrangement.spacedBy(10.dp)
    ) {
        // Watch Power Diagnostics Card
        Card(
            shape = RoundedCornerShape(16.dp),
            colors = CardDefaults.cardColors(containerColor = XiaoColors.Surface),
            modifier = Modifier
                .fillMaxWidth()
                .border(1.dp, XiaoColors.Border, RoundedCornerShape(16.dp))
        ) {
            Column(modifier = Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text("Power Diagnostics", style = MaterialTheme.typography.titleMedium)
                    TextButton(onClick = { vm.refreshWatchDiagnostics() }) { Text("Poll Diag") }
                }
                val d = state.diag
                if (d == null) {
                    Text(
                        "Tap Poll Diag (requires xw_* firmware) to inspect battery mV, deep-sleep time, and wake counters.",
                        style = MaterialTheme.typography.bodySmall
                    )
                } else {
                    Text(
                        "Battery: ${d.battMv} mV (${d.battPct}%${if (d.charging) ", chg" else ""})  •  Steps: ${d.steps}  •  IMU: ${if (d.imuOk) "OK" else "ERR"}",
                        style = MaterialTheme.typography.bodySmall
                    )
                    Text(
                        "Sleep: ${d.totalSleepSec / 60}m total (last ${d.lastSleepSec}s, enter ${d.sleepEnterMv} mV)",
                        style = MaterialTheme.typography.bodySmall
                    )
                    Text(
                        "Wakes — Touch: ${d.wakesTouch}  •  IMU: ${d.wakesImu} (flt ${d.imuFiltered})  •  BLE: ${d.wakesBle}",
                        style = MaterialTheme.typography.bodySmall
                    )
                }
            }
        }

        // Quick Preset Chips
        FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            AssistChip(onClick = { vm.sendRawCommand(WatchProtocol.buildDiagGet()) }, label = { Text("xw_diag_get") })
            AssistChip(onClick = { vm.sendRawCommand(WatchProtocol.buildCfgGet()) }, label = { Text("xw_cfg_get") })
            AssistChip(onClick = { vm.sendRawCommand(WatchProtocol.buildAlarmGet()) }, label = { Text("xw_alarm_get") })
            AssistChip(onClick = { vm.requestActFetch(since24h = true) }, label = { Text("actfetch") })
            AssistChip(onClick = { vm.syncTimeOnly() }, label = { Text("setTime") })
            AssistChip(onClick = { vm.clearConsole() }, label = { Text("Clear") })
        }

        // Live BLE NUS Console
        LazyColumn(
            state = listState,
            modifier = Modifier
                .weight(1f)
                .fillMaxWidth()
                .clip(RoundedCornerShape(14.dp))
                .background(Color(0xFF070A0E))
                .border(1.dp, XiaoColors.Border, RoundedCornerShape(14.dp))
                .padding(10.dp),
            verticalArrangement = Arrangement.spacedBy(4.dp)
        ) {
            if (entries.isEmpty()) {
                item {
                    Text(
                        "Live NUS TX/RX traffic will appear here.",
                        fontFamily = FontFamily.Monospace,
                        fontSize = 11.sp,
                        color = XiaoColors.TextSecondary
                    )
                }
            } else {
                items(entries) { e ->
                    val dirColor = when (e.direction) {
                        "TX" -> XiaoColors.Cyan
                        "RX" -> XiaoColors.Emerald
                        else -> XiaoColors.Amber
                    }
                    Row {
                        Text(
                            text = "${e.timestamp} ",
                            fontFamily = FontFamily.Monospace,
                            fontSize = 11.sp,
                            color = XiaoColors.TextSecondary
                        )
                        Text(
                            text = "${e.direction} ",
                            fontFamily = FontFamily.Monospace,
                            fontSize = 11.sp,
                            fontWeight = FontWeight.Bold,
                            color = dirColor
                        )
                        Text(
                            text = e.text,
                            fontFamily = FontFamily.Monospace,
                            fontSize = 11.sp,
                            color = XiaoColors.TextPrimary
                        )
                    }
                }
            }
        }

        // Raw Command Input
        Row(
            modifier = Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(8.dp)
        ) {
            OutlinedTextField(
                value = rawCmd,
                onValueChange = { rawCmd = it },
                placeholder = { Text("{\"t\":\"find\",\"n\":true}") },
                singleLine = true,
                modifier = Modifier.weight(1f)
            )
            Button(
                onClick = {
                    vm.sendRawCommand(rawCmd)
                    rawCmd = ""
                },
                colors = ButtonDefaults.buttonColors(containerColor = XiaoColors.Cyan, contentColor = Color(0xFF001C24))
            ) {
                Icon(Icons.AutoMirrored.Rounded.Send, contentDescription = "Send")
            }
        }
    }
}
