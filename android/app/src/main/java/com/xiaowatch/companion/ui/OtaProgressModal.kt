package com.xiaowatch.companion.ui

import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.BluetoothSearching
import androidx.compose.material.icons.rounded.CheckCircle
import androidx.compose.material.icons.rounded.Download
import androidx.compose.material.icons.rounded.ErrorOutline
import androidx.compose.material.icons.rounded.Info
import androidx.compose.material.icons.rounded.RadioButtonUnchecked
import androidx.compose.material.icons.rounded.RestartAlt
import androidx.compose.material.icons.rounded.Sync
import androidx.compose.material.icons.rounded.VerifiedUser
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.xiaowatch.companion.ota.OtaStage
import com.xiaowatch.companion.ota.OtaUiState
import com.xiaowatch.companion.ui.theme.XiaoColors
import java.util.Locale

private enum class StepStatus { DONE, ACTIVE, PENDING }

@Composable
fun OtaProgressModal(
    otaState: OtaUiState,
    fromVersion: String,
    onCancel: () -> Unit,
    onHide: () -> Unit,
    onDismissDone: () -> Unit,
    onRetry: () -> Unit
) {
    val stage = otaState.stage
    val borderColor = when (stage) {
        OtaStage.COMPLETE -> XiaoColors.Emerald.copy(alpha = 0.7f)
        OtaStage.ERROR -> XiaoColors.Crimson.copy(alpha = 0.7f)
        else -> XiaoColors.Cyan.copy(alpha = 0.55f)
    }
    val accentColor = when (stage) {
        OtaStage.COMPLETE -> XiaoColors.Emerald
        OtaStage.ERROR -> XiaoColors.Crimson
        else -> XiaoColors.Cyan
    }

    val spinTransition = rememberInfiniteTransition(label = "otaSpin")
    val spinAngle by spinTransition.animateFloat(
        initialValue = 0f,
        targetValue = 360f,
        animationSpec = infiniteRepeatable(tween(durationMillis = 1100, easing = LinearEasing)),
        label = "otaSpinAngle"
    )

    val activeStepIndex = when (stage) {
        OtaStage.DOWNLOADING -> 0
        OtaStage.REBOOTING_DFU -> 1
        OtaStage.SCANNING_DFU -> 2
        OtaStage.FLASHING -> 3
        OtaStage.VALIDATING -> 4
        OtaStage.RECONNECTING -> 5
        OtaStage.COMPLETE -> 6
        else -> -1
    }

    val steps = listOf(
        "Download update" to (otaState.latestRelease?.otaZipName ?: "xiaowatch_ota.zip"),
        "Prepare watch for update" to "",
        "Connect to updater" to "",
        "Transfer update to watch" to "",
        "Verify & install on watch" to "",
        "Restart & confirm version" to ""
    )

    Dialog(
        onDismissRequest = {
            if (!otaState.isActive) {
                if (stage == OtaStage.COMPLETE) onDismissDone() else onHide()
            }
        },
        properties = DialogProperties(
            dismissOnBackPress = !otaState.isActive,
            dismissOnClickOutside = !otaState.isActive,
            usePlatformDefaultWidth = false
        )
    ) {
        Surface(
            shape = RoundedCornerShape(24.dp),
            color = XiaoColors.Surface,
            modifier = Modifier
                .fillMaxWidth(0.92f)
                .border(1.dp, borderColor, RoundedCornerShape(24.dp))
        ) {
            Column(
                modifier = Modifier.padding(22.dp),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.spacedBy(14.dp)
            ) {
                // Header
                Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(2.dp)) {
                    Text(
                        text = when (stage) {
                            OtaStage.COMPLETE -> "Update Complete"
                            OtaStage.ERROR -> "Update Failed"
                            else -> "Firmware Update"
                        },
                        style = MaterialTheme.typography.titleLarge,
                        fontWeight = FontWeight.Bold,
                        color = XiaoColors.TextPrimary
                    )
                    val targetVer = otaState.targetVersion.ifBlank { otaState.latestRelease?.version.orEmpty() }
                    val fromLabel = fromVersion.ifBlank { "current" }
                    if (targetVer.isNotBlank()) {
                        Text(
                            text = "v$fromLabel → v$targetVer",
                            style = MaterialTheme.typography.bodySmall,
                            color = accentColor
                        )
                    }
                    if (otaState.dfuModeLabel.isNotBlank()) {
                        Text(
                            text = otaState.dfuModeLabel,
                            fontSize = 11.sp,
                            color = if (otaState.dfuHighSpeed) XiaoColors.Emerald else XiaoColors.TextSecondary
                        )
                    }
                }

                // 136 dp Circular Radial Gauge
                Box(
                    contentAlignment = Alignment.Center,
                    modifier = Modifier.size(136.dp)
                ) {
                    Canvas(modifier = Modifier.size(136.dp)) {
                        val strokeW = 10.dp.toPx()
                        val pad = strokeW / 2f
                        val arcSize = Size(size.width - strokeW, size.height - strokeW)
                        val topLeft = Offset(pad, pad)

                        // Track ring
                        drawArc(
                            color = XiaoColors.SurfaceElevated,
                            startAngle = 0f,
                            sweepAngle = 360f,
                            useCenter = false,
                            topLeft = topLeft,
                            size = arcSize,
                            style = Stroke(width = strokeW, cap = StrokeCap.Round)
                        )

                        when (stage) {
                            OtaStage.DOWNLOADING -> {
                                val sweep = (otaState.downloadPct.coerceIn(0, 100) / 100f) * 360f
                                drawArc(
                                    color = XiaoColors.Cyan,
                                    startAngle = -90f,
                                    sweepAngle = sweep.coerceAtLeast(4f),
                                    useCenter = false,
                                    topLeft = topLeft,
                                    size = arcSize,
                                    style = Stroke(width = strokeW, cap = StrokeCap.Round)
                                )
                            }
                            OtaStage.FLASHING -> {
                                val sweep = (otaState.flashPct.coerceIn(0, 100) / 100f) * 360f
                                drawArc(
                                    color = XiaoColors.Cyan,
                                    startAngle = -90f,
                                    sweepAngle = sweep.coerceAtLeast(4f),
                                    useCenter = false,
                                    topLeft = topLeft,
                                    size = arcSize,
                                    style = Stroke(width = strokeW, cap = StrokeCap.Round)
                                )
                            }
                            OtaStage.REBOOTING_DFU,
                            OtaStage.SCANNING_DFU,
                            OtaStage.VALIDATING,
                            OtaStage.RECONNECTING -> {
                                drawArc(
                                    color = XiaoColors.Cyan,
                                    startAngle = spinAngle,
                                    sweepAngle = 92f,
                                    useCenter = false,
                                    topLeft = topLeft,
                                    size = arcSize,
                                    style = Stroke(width = strokeW, cap = StrokeCap.Round)
                                )
                            }
                            OtaStage.COMPLETE -> {
                                drawArc(
                                    color = XiaoColors.Emerald,
                                    startAngle = 0f,
                                    sweepAngle = 360f,
                                    useCenter = false,
                                    topLeft = topLeft,
                                    size = arcSize,
                                    style = Stroke(width = strokeW, cap = StrokeCap.Round)
                                )
                            }
                            OtaStage.ERROR -> {
                                drawArc(
                                    color = XiaoColors.Crimson,
                                    startAngle = 0f,
                                    sweepAngle = 360f,
                                    useCenter = false,
                                    topLeft = topLeft,
                                    size = arcSize,
                                    style = Stroke(width = strokeW, cap = StrokeCap.Round)
                                )
                            }
                            else -> Unit
                        }
                    }

                    // Center content inside gauge
                    when (stage) {
                        OtaStage.DOWNLOADING -> {
                            Column(horizontalAlignment = Alignment.CenterHorizontally) {
                                Text(
                                    text = "${otaState.downloadPct}%",
                                    fontSize = 26.sp,
                                    fontWeight = FontWeight.Bold,
                                    color = XiaoColors.TextPrimary
                                )
                                Text(
                                    text = "Download",
                                    fontSize = 11.sp,
                                    color = XiaoColors.TextSecondary
                                )
                            }
                        }
                        OtaStage.FLASHING -> {
                            Column(horizontalAlignment = Alignment.CenterHorizontally) {
                                Text(
                                    text = "${otaState.flashPct}%",
                                    fontSize = 26.sp,
                                    fontWeight = FontWeight.Bold,
                                    color = XiaoColors.TextPrimary
                                )
                                if (otaState.speedKbps > 0f) {
                                    Text(
                                        text = String.format(Locale.US, "%.1f kB/s", otaState.speedKbps),
                                        fontSize = 11.sp,
                                        color = XiaoColors.Cyan
                                    )
                                }
                            }
                        }
                        OtaStage.REBOOTING_DFU -> {
                            Icon(Icons.Rounded.RestartAlt, contentDescription = null, tint = XiaoColors.Cyan, modifier = Modifier.size(40.dp))
                        }
                        OtaStage.SCANNING_DFU -> {
                            Icon(Icons.AutoMirrored.Rounded.BluetoothSearching, contentDescription = null, tint = XiaoColors.Cyan, modifier = Modifier.size(40.dp))
                        }
                        OtaStage.VALIDATING -> {
                            Icon(Icons.Rounded.VerifiedUser, contentDescription = null, tint = XiaoColors.Cyan, modifier = Modifier.size(40.dp))
                        }
                        OtaStage.RECONNECTING -> {
                            Icon(Icons.Rounded.Sync, contentDescription = null, tint = XiaoColors.Cyan, modifier = Modifier.size(40.dp))
                        }
                        OtaStage.COMPLETE -> {
                            Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(2.dp)) {
                                Icon(Icons.Rounded.CheckCircle, contentDescription = null, tint = XiaoColors.Emerald, modifier = Modifier.size(36.dp))
                                val shownVer = otaState.confirmedVersion.ifBlank { otaState.targetVersion }
                                if (shownVer.isNotBlank()) {
                                    Text(
                                        text = "v$shownVer",
                                        fontSize = 14.sp,
                                        fontWeight = FontWeight.Bold,
                                        color = XiaoColors.Emerald
                                    )
                                }
                            }
                        }
                        OtaStage.ERROR -> {
                            Icon(Icons.Rounded.ErrorOutline, contentDescription = null, tint = XiaoColors.Crimson, modifier = Modifier.size(44.dp))
                        }
                        else -> {
                            Icon(Icons.Rounded.Download, contentDescription = null, tint = XiaoColors.Cyan, modifier = Modifier.size(40.dp))
                        }
                    }
                }

                // Live status / error text
                Text(
                    text = if (stage == OtaStage.ERROR) otaState.errorMessage.ifBlank { "Update failed." }
                    else otaState.statusMessage.ifBlank { "Preparing update…" },
                    style = MaterialTheme.typography.bodyMedium,
                    color = if (stage == OtaStage.ERROR) XiaoColors.Crimson else XiaoColors.TextPrimary,
                    textAlign = TextAlign.Center
                )

                // Compact DFU trace box on error
                if (stage == OtaStage.ERROR && otaState.dfuTrace.isNotEmpty()) {
                    Column(
                        modifier = Modifier
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(10.dp))
                            .background(Color(0xFF0A0D12))
                            .border(1.dp, XiaoColors.Crimson.copy(alpha = 0.35f), RoundedCornerShape(10.dp))
                            .padding(horizontal = 10.dp, vertical = 8.dp),
                        verticalArrangement = Arrangement.spacedBy(2.dp)
                    ) {
                        Text(
                            text = "DFU Trace (last ${minOf(otaState.dfuTrace.size, 8)} lines)",
                            fontSize = 10.sp,
                            fontWeight = FontWeight.SemiBold,
                            color = XiaoColors.TextSecondary
                        )
                        otaState.dfuTrace.takeLast(8).forEach { line ->
                            Text(
                                text = line,
                                fontFamily = FontFamily.Monospace,
                                fontSize = 9.sp,
                                lineHeight = 12.sp,
                                color = XiaoColors.TextPrimary.copy(alpha = 0.88f)
                            )
                        }
                    }
                }

                // 6-step checklist
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(14.dp))
                        .background(XiaoColors.SurfaceElevated)
                        .padding(horizontal = 12.dp, vertical = 10.dp),
                    verticalArrangement = Arrangement.spacedBy(7.dp)
                ) {
                    steps.forEachIndexed { idx, (label, detail) ->
                        val st = when {
                            stage == OtaStage.COMPLETE -> StepStatus.DONE
                            activeStepIndex > idx -> StepStatus.DONE
                            activeStepIndex == idx -> StepStatus.ACTIVE
                            else -> StepStatus.PENDING
                        }
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.spacedBy(10.dp),
                            modifier = Modifier.fillMaxWidth()
                        ) {
                            when (st) {
                                StepStatus.DONE -> Icon(
                                    Icons.Rounded.CheckCircle,
                                    contentDescription = null,
                                    tint = XiaoColors.Emerald,
                                    modifier = Modifier.size(16.dp)
                                )
                                StepStatus.ACTIVE -> Box(
                                    modifier = Modifier
                                        .size(16.dp)
                                        .clip(CircleShape)
                                        .background(XiaoColors.Cyan.copy(alpha = 0.22f))
                                        .border(2.dp, XiaoColors.Cyan, CircleShape),
                                    contentAlignment = Alignment.Center
                                ) {
                                    Box(
                                        modifier = Modifier
                                            .size(6.dp)
                                            .clip(CircleShape)
                                            .background(XiaoColors.Cyan)
                                    )
                                }
                                StepStatus.PENDING -> Icon(
                                    Icons.Rounded.RadioButtonUnchecked,
                                    contentDescription = null,
                                    tint = XiaoColors.TextSecondary.copy(alpha = 0.45f),
                                    modifier = Modifier.size(16.dp)
                                )
                            }
                            Text(
                                text = label,
                                style = MaterialTheme.typography.bodySmall,
                                fontWeight = if (st == StepStatus.ACTIVE) FontWeight.SemiBold else FontWeight.Normal,
                                color = when (st) {
                                    StepStatus.DONE -> XiaoColors.TextPrimary
                                    StepStatus.ACTIVE -> XiaoColors.Cyan
                                    StepStatus.PENDING -> XiaoColors.TextSecondary
                                },
                                modifier = Modifier.weight(1f)
                            )
                            if (detail.isNotBlank() && st != StepStatus.PENDING) {
                                Text(
                                    text = detail,
                                    fontSize = 10.sp,
                                    color = XiaoColors.TextSecondary
                                )
                            }
                        }
                    }
                }

                // Helpful watch-screen note while bootloader owns the device
                if (stage in listOf(
                        OtaStage.REBOOTING_DFU,
                        OtaStage.SCANNING_DFU,
                        OtaStage.FLASHING,
                        OtaStage.VALIDATING,
                        OtaStage.RECONNECTING
                    )
                ) {
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(12.dp))
                            .background(XiaoColors.Cyan.copy(alpha = 0.10f))
                            .border(1.dp, XiaoColors.Cyan.copy(alpha = 0.30f), RoundedCornerShape(12.dp))
                            .padding(10.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(8.dp)
                    ) {
                        Icon(
                            Icons.Rounded.Info,
                            contentDescription = null,
                            tint = XiaoColors.Cyan,
                            modifier = Modifier.size(18.dp)
                        )
                        Text(
                            text = if (otaState.dfuHighSpeed) {
                                "High-speed mode active (~1 min). Your watch screen stays dark while installing — keep your phone nearby until Step 6 finishes."
                            } else {
                                "Legacy bootloader detected (~4–5 min). Upgrade the watch bootloader to Adafruit v0.11.0 once over USB to unlock ~1 min updates."
                            },
                            fontSize = 11.sp,
                            lineHeight = 15.sp,
                            color = XiaoColors.TextSecondary
                        )
                    }
                }

                // Stage-specific action buttons
                when (stage) {
                    OtaStage.DOWNLOADING,
                    OtaStage.REBOOTING_DFU,
                    OtaStage.SCANNING_DFU,
                    OtaStage.FLASHING -> {
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.spacedBy(10.dp),
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            OutlinedButton(onClick = onCancel, modifier = Modifier.weight(1f)) {
                                Text("Cancel")
                            }
                            TextButton(onClick = onHide, modifier = Modifier.weight(1f)) {
                                Text("Hide")
                            }
                        }
                    }
                    OtaStage.VALIDATING,
                    OtaStage.RECONNECTING -> {
                        OutlinedButton(onClick = onHide, modifier = Modifier.fillMaxWidth()) {
                            Text("Hide (Keep Watching)")
                        }
                    }
                    OtaStage.COMPLETE -> {
                        Button(
                            onClick = onDismissDone,
                            modifier = Modifier.fillMaxWidth(),
                            colors = ButtonDefaults.buttonColors(
                                containerColor = XiaoColors.Emerald,
                                contentColor = Color(0xFF001C12)
                            )
                        ) {
                            Text("Done")
                        }
                    }
                    OtaStage.ERROR -> {
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.spacedBy(10.dp)
                        ) {
                            OutlinedButton(onClick = onHide, modifier = Modifier.weight(1f)) {
                                Text("Dismiss")
                            }
                            if (otaState.latestRelease != null) {
                                Button(
                                    onClick = onRetry,
                                    modifier = Modifier.weight(1f),
                                    colors = ButtonDefaults.buttonColors(
                                        containerColor = XiaoColors.Cyan,
                                        contentColor = Color(0xFF001C24)
                                    )
                                ) {
                                    Text("Retry")
                                }
                            }
                        }
                    }
                    else -> {
                        OutlinedButton(onClick = onHide, modifier = Modifier.fillMaxWidth()) {
                            Text("Close")
                        }
                    }
                }
            }
        }
    }
}
