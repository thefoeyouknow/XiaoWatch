package com.xiaowatch.companion.ui

import android.graphics.Paint
import android.graphics.Typeface
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.drawIntoCanvas
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.delay
import java.util.Calendar
import java.util.Locale
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.min
import kotlin.math.sin

data class WatchFacePreviewData(
    val faceIndex: Int = 0,         // 0=Pilot, 1=Digital, 2=Orbital
    val accentTheme: Int = 0,       // 0=Cyan, 1=Amber, 2=Emerald, 3=Crimson, 4=Ice
    val nightRedMode: Int = 0,      // 0=Off, 1=Auto (22:30-06:30), 2=On
    val timeFormat12h: Boolean = true,
    val dualTzOffsetH: Int = 0,
    val batteryPct: Int = 84,
    val charging: Boolean = false,
    val steps: Int = 4280,
    val stepGoal: Int = 8000,
    val bleConnected: Boolean = true,
    val weatherTempStr: String = "72°",
    val weatherCond: String = "Clear"
)

private val FirmwareAccents = listOf(
    Color(0xFF00E5FF), // 0: Cyan
    Color(0xFFFFB300), // 1: Amber
    Color(0xFF00E676), // 2: Emerald
    Color(0xFFFF5252), // 3: Crimson
    Color(0xFF90CAF9)  // 4: Ice
)

private val DayNames = arrayOf("SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT")
private val MonthNames = arrayOf("JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC")

private fun isNightRedActive(nightRedMode: Int, hour: Int, min: Int): Boolean {
    return when (nightRedMode) {
        2 -> true
        1 -> {
            val mins = hour * 60 + min
            mins >= (22 * 60 + 30) || mins < (6 * 60 + 30)
        }
        else -> false
    }
}

private fun batteryColorFor(pct: Int, charging: Boolean, nightRed: Boolean): Color {
    if (nightRed) return Color(0xFFCC2020)
    if (charging) return Color(0xFF00E5FF)
    return when {
        pct > 50 -> Color(0xFF00E676)
        pct > 20 -> Color(0xFFFFB300)
        else -> Color(0xFFFF5252)
    }
}

private fun formatStepsComma(steps: Int): String {
    return if (steps >= 1000) String.format(Locale.US, "%,d", steps) else "$steps"
}

private fun formatStepsCompact(steps: Int): String {
    return if (steps >= 1000) {
        String.format(Locale.US, "%d.%dk", steps / 1000, (steps % 1000) / 100)
    } else {
        "$steps"
    }
}

/**
 * Live-rendered round preview matching XiaoWatch's real 240x240 GC9A01A watch faces:
 *   0 = Pilot   (Aviation dial, Flieger sword hands, 12 o'clock triangle, weather pill, date aperture)
 *   1 = Digital (Dual side bezel arcs, calendar pill, dead-centered hero HH:MM, AM/PM + SS strip, STEPS | POWER, BLE pill)
 *   2 = Orbital (Side Steps/Battery arcs, outer live seconds sweep, 60-tick chapter ring, 3D Dauphine hands)
 */
@Composable
fun WatchFacePreview(
    data: WatchFacePreviewData,
    modifier: Modifier = Modifier,
    sizeDp: Dp = 112.dp,
    showBezel: Boolean = true,
    liveTick: Boolean = true
) {
    var nowMs by remember { mutableLongStateOf(System.currentTimeMillis()) }

    if (liveTick) {
        LaunchedEffect(Unit) {
            while (true) {
                nowMs = System.currentTimeMillis()
                val sleepMs = 1000L - (nowMs % 1000L)
                delay(sleepMs.coerceIn(100L, 1000L))
            }
        }
    }

    Canvas(modifier = modifier.size(sizeDp)) {
        val cal = Calendar.getInstance().apply { timeInMillis = nowMs }
        val hour24 = cal.get(Calendar.HOUR_OF_DAY)
        val minute = cal.get(Calendar.MINUTE)
        val second = cal.get(Calendar.SECOND)
        val dayOfWeek = DayNames[(cal.get(Calendar.DAY_OF_WEEK) - 1).coerceIn(0, 6)]
        val month = MonthNames[cal.get(Calendar.MONTH).coerceIn(0, 11)]
        val dayNum = cal.get(Calendar.DAY_OF_MONTH)

        val nightRed = isNightRedActive(data.nightRedMode, hour24, minute)
        val accent = if (nightRed) Color(0xFFFF2828) else FirmwareAccents[data.accentTheme.coerceIn(0, 4)]
        val textCol = if (nightRed) Color(0xFFFF4040) else Color(0xFFF4F7FC)
        val mutedCol = if (nightRed) Color(0xFF992020) else Color(0xFF78909C)

        val minDim = min(size.width, size.height)
        val cx = size.width / 2f
        val cy = size.height / 2f
        val outerR = minDim / 2f

        val dialR = if (showBezel) {
            // Outer metallic 2-stage chamfered watch bezel
            drawCircle(
                brush = Brush.linearGradient(
                    colors = listOf(Color(0xFF4A5568), Color(0xFF1F2633), Color(0xFF394457), Color(0xFF12161E)),
                    start = Offset(cx - outerR, cy - outerR),
                    end = Offset(cx + outerR, cy + outerR)
                ),
                radius = outerR,
                center = Offset(cx, cy)
            )
            // Inner chamfer groove
            drawCircle(
                color = Color(0xFF0A0D12),
                radius = outerR * 0.90f,
                center = Offset(cx, cy)
            )
            // Crisp specular rim
            drawCircle(
                brush = Brush.linearGradient(
                    colors = listOf(Color.White.copy(alpha = 0.28f), Color.Transparent, Color.White.copy(alpha = 0.12f)),
                    start = Offset(cx - outerR, cy - outerR),
                    end = Offset(cx + outerR, cy + outerR)
                ),
                radius = outerR * 0.97f,
                center = Offset(cx, cy),
                style = Stroke(width = (outerR * 0.025f).coerceAtLeast(1f))
            )
            outerR * 0.86f
        } else {
            outerR
        }

        // Dial background gradient (exact firmware RGB stops)
        val bgColors = if (nightRed) {
            listOf(Color(0xFF160202), Color(0xFF040000))
        } else {
            when (data.faceIndex) {
                0 -> listOf(Color(0xFF121C32), Color(0xFF050811))
                1 -> listOf(Color(0xFF101A30), Color(0xFF050912))
                else -> listOf(Color(0xFF0F172B), Color(0xFF040710))
            }
        }
        drawCircle(
            brush = Brush.verticalGradient(colors = bgColors, startY = cy - dialR, endY = cy + dialR),
            radius = dialR,
            center = Offset(cx, cy)
        )

        val dualLabel = if (data.dualTzOffsetH != 0) {
            val h2 = ((hour24 + data.dualTzOffsetH) % 24 + 24) % 24
            if (data.timeFormat12h) {
                val h12 = when {
                    h2 == 0 -> 12
                    h2 > 12 -> h2 - 12
                    else -> h2
                }
                val suffix = if (h2 >= 12) "P" else "A"
                String.format(Locale.US, "%+dh %d:%02d%s", data.dualTzOffsetH, h12, minute, suffix)
            } else {
                String.format(Locale.US, "%+dh %02d:%02d", data.dualTzOffsetH, h2, minute)
            }
        } else null

        when (data.faceIndex) {
            0 -> drawPilotFace(
                cx, cy, dialR, hour24, minute, second, dayOfWeek, month, dayNum,
                data, nightRed, accent, textCol, mutedCol, dualLabel
            )
            1 -> drawDigitalFace(
                cx, cy, dialR, hour24, minute, second, dayOfWeek, month, dayNum,
                data, nightRed, accent, textCol, mutedCol, dualLabel
            )
            else -> drawOrbitalFace(
                cx, cy, dialR, hour24, minute, second, dayOfWeek, month, dayNum,
                data, nightRed, accent, textCol, mutedCol, dualLabel
            )
        }

        // Subtle curved crystal glass reflection highlight
        if (showBezel) {
            drawArc(
                brush = Brush.verticalGradient(
                    colors = listOf(Color.White.copy(alpha = 0.11f), Color.Transparent),
                    startY = cy - dialR,
                    endY = cy - dialR * 0.1f
                ),
                startAngle = 205f,
                sweepAngle = 130f,
                useCenter = false,
                topLeft = Offset(cx - dialR * 0.94f, cy - dialR * 0.94f),
                size = Size(dialR * 1.88f, dialR * 1.88f),
                style = Stroke(width = (dialR * 0.08f).coerceAtLeast(1.5f), cap = StrokeCap.Round)
            )
        }
    }
}

private fun DrawScope.drawArcScaleTicks(
    cx: Float,
    cy: Float,
    rIn: Float,
    rOut: Float,
    startDeg: Float,
    spanDeg: Float,
    divs: Int,
    color: Color,
    strokeW: Float
) {
    if (divs <= 1) return
    for (i in 1 until divs) {
        val ang = (startDeg + (spanDeg * i) / divs) * (PI / 180.0)
        val c = cos(ang).toFloat()
        val s = sin(ang).toFloat()
        drawLine(
            color = color,
            start = Offset(cx + c * rIn, cy + s * rIn),
            end = Offset(cx + c * rOut, cy + s * rOut),
            strokeWidth = strokeW
        )
    }
}

private fun DrawScope.drawPilotFace(
    cx: Float,
    cy: Float,
    r: Float,
    hour24: Int,
    minute: Int,
    second: Int,
    dayOfWeek: String,
    month: String,
    dayNum: Int,
    data: WatchFacePreviewData,
    nightRed: Boolean,
    accent: Color,
    textCol: Color,
    mutedCol: Color,
    dualLabel: String?
) {
    val u = r / 120f
    val borderCol = if (nightRed) Color(0xFF4D1010) else Color(0xFF243450)
    val wellBg = if (nightRed) Color(0xFF100202) else Color(0xFF060A14)

    // Recessed circular 6 o'clock battery subdial well (r = 26u at cy + 60u)
    drawCircle(color = wellBg, radius = 26f * u, center = Offset(cx, cy + 60f * u))
    drawCircle(
        color = borderCol,
        radius = 26f * u,
        center = Offset(cx, cy + 60f * u),
        style = Stroke(width = (1f * u).coerceAtLeast(0.6f))
    )

    // 60 outer minute ticks + 11 hour ticks (skip 12 o'clock for triangle)
    for (i in 1 until 60) {
        val ang = (i * 6.0 - 90.0) * PI / 180.0
        val major = i % 5 == 0
        val cardinal = i % 15 == 0
        val rOut = 117f * u
        val rIn = (if (cardinal) 105f else if (major) 107f else 112f) * u
        val col = if (nightRed) {
            when {
                cardinal -> Color(0xFFFF4040)
                major -> Color(0xFFCC2828)
                else -> Color(0xFF551212)
            }
        } else {
            when {
                cardinal -> Color(0xFFDCFFF0)
                major -> Color(0xFFE8EEF5)
                else -> Color(0xFF4E5C78)
            }
        }
        val w = (if (cardinal) 3f else if (major) 2f else 1f) * u
        drawLine(
            color = col,
            start = Offset(cx + cos(ang).toFloat() * rIn, cy + sin(ang).toFloat() * rIn),
            end = Offset(cx + cos(ang).toFloat() * rOut, cy + sin(ang).toFloat() * rOut),
            strokeWidth = w.coerceAtLeast(0.6f)
        )
    }

    // Classic Pilot 12 o'clock luminous triangle + subtle halo + flanking dots
    val lume = if (nightRed) Color(0xFFFF3333) else Color(0xFFDCFFF0)
    val haloPath = Path().apply {
        moveTo(cx, cy - 119f * u)
        lineTo(cx - 9f * u, cy - 105f * u)
        lineTo(cx + 9f * u, cy - 105f * u)
        close()
    }
    drawPath(haloPath, color = lume.copy(alpha = 0.20f))

    val triPath = Path().apply {
        moveTo(cx, cy - 117f * u)
        lineTo(cx - 7f * u, cy - 107f * u)
        lineTo(cx + 7f * u, cy - 107f * u)
        close()
    }
    drawPath(triPath, color = lume)
    drawCircle(color = lume, radius = (2f * u).coerceAtLeast(0.8f), center = Offset(cx - 12f * u, cy - 112f * u))
    drawCircle(color = lume, radius = (2f * u).coerceAtLeast(0.8f), center = Offset(cx + 12f * u, cy - 112f * u))

    // 12 crisp hour numerals (exact firmware offsets)
    val hourOffsets = arrayOf(
        0f to -93f, 47f to -81f, 81f to -47f, 92f to 0f,
        81f to 47f, 47f to 81f, 0f to 94f, -47f to 81f,
        -81f to 47f, -92f to 0f, -82f to -48f, -47f to -81f
    )
    val hourLabels = arrayOf("12", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11")
    for (i in 0 until 12) {
        val (ox, oy) = hourOffsets[i]
        drawCenteredTextMiddle(
            text = hourLabels[i],
            x = cx + ox * u,
            centerY = cy + oy * u,
            sizePx = 15.5f * u,
            color = textCol,
            bold = true
        )
    }

    // Recessed 12 o'clock Weather Sub-Dial Pill (88u x 36u at cy - 54u)
    val wxW = 88f * u
    val wxH = 36f * u
    val wxTop = cy - 54f * u - wxH / 2f
    drawRoundRect(
        color = if (nightRed) Color(0xFF120202) else Color(0xFF060A14),
        topLeft = Offset(cx - wxW / 2f, wxTop),
        size = Size(wxW, wxH),
        cornerRadius = CornerRadius(14f * u, 14f * u)
    )
    drawRoundRect(
        color = borderCol,
        topLeft = Offset(cx - wxW / 2f, wxTop),
        size = Size(wxW, wxH),
        cornerRadius = CornerRadius(14f * u, 14f * u),
        style = Stroke(width = (1f * u).coerceAtLeast(0.6f))
    )
    drawCenteredTextMiddle(
        text = data.weatherTempStr,
        x = cx,
        centerY = cy - 60f * u,
        sizePx = 14f * u,
        color = if (nightRed) textCol else Color(0xFFE8EEF5),
        bold = true
    )
    drawCenteredTextMiddle(
        text = data.weatherCond,
        x = cx,
        centerY = cy - 45f * u,
        sizePx = 9.5f * u,
        color = if (nightRed) Color(0xFFBB2222) else Color(0xFF8FA7C7),
        bold = false
    )

    // Subdial Steps (cy - 24u)
    drawCenteredTextMiddle(
        text = formatStepsComma(data.steps),
        x = cx,
        centerY = cy - 24f * u,
        sizePx = 11.5f * u,
        color = accent,
        bold = true
    )

    // Day of Week (9 o'clock, cx - 56u, emerald / night red)
    drawCenteredTextMiddle(
        text = dayOfWeek,
        x = cx - 56f * u,
        centerY = cy,
        sizePx = 12f * u,
        color = if (nightRed) Color(0xFFFF3333) else Color(0xFF00E676),
        bold = true,
        letterSpacing = 0.06f
    )

    // Month (cx + 54u, cy - 19u) & Beveled Date Aperture (28u x 22u at cx + 54u, cy)
    drawCenteredTextMiddle(
        text = month,
        x = cx + 54f * u,
        centerY = cy - 19f * u,
        sizePx = 10.5f * u,
        color = mutedCol,
        bold = true,
        letterSpacing = 0.06f
    )
    val dW = 28f * u
    val dH = 22f * u
    val dX = cx + 54f * u - dW / 2f
    val dY = cy - dH / 2f
    drawRoundRect(
        brush = Brush.verticalGradient(
            colors = if (nightRed) listOf(Color(0xFF100202), Color(0xFF1E0404))
            else listOf(Color(0xFF070B14), Color(0xFF131D30)),
            startY = dY,
            endY = dY + dH
        ),
        topLeft = Offset(dX, dY),
        size = Size(dW, dH),
        cornerRadius = CornerRadius(4f * u, 4f * u)
    )
    drawRoundRect(
        color = if (nightRed) accent else Color(0xFF00E676),
        topLeft = Offset(dX, dY),
        size = Size(dW, dH),
        cornerRadius = CornerRadius(4f * u, 4f * u),
        style = Stroke(width = (1f * u).coerceAtLeast(0.6f))
    )
    drawCenteredTextMiddle(
        text = "$dayNum",
        x = cx + 54f * u,
        centerY = cy,
        sizePx = 12.5f * u,
        color = textCol,
        bold = true
    )

    // BLE status (cy + 22u)
    val bleCol = if (nightRed) {
        if (data.bleConnected) Color(0xFFFF3333) else Color(0xFF771818)
    } else {
        if (data.bleConnected) Color(0xFF00E676) else Color(0xFF5A6A85)
    }
    drawCenteredTextMiddle(
        text = if (data.bleConnected) "SYNC" else "BLE",
        x = cx,
        centerY = cy + 22f * u,
        sizePx = 10f * u,
        color = bleCol,
        bold = true
    )

    // Optional Dual TZ overlay (cy + 38u)
    if (dualLabel != null) {
        drawCenteredTextMiddle(
            text = dualLabel,
            x = cx,
            centerY = cy + 38f * u,
            sizePx = 9.5f * u,
            color = accent.copy(alpha = 0.85f),
            bold = false
        )
    }

    // Battery percentage inside recessed 6 o'clock well (cy + 60u)
    val batStr = if (data.batteryPct >= 0) "${data.batteryPct}%" else "--"
    drawCenteredTextMiddle(
        text = batStr,
        x = cx,
        centerY = cy + 60f * u,
        sizePx = 13f * u,
        color = batteryColorFor(data.batteryPct, data.charging, nightRed),
        bold = true
    )

    // Flieger Sword Hands (exact firmware lengths: hour=62u, min=92u, sec=108u/tail=24u)
    val hourAng = (((hour24 % 12) + minute / 60f) * 30f - 90f) * (PI / 180.0)
    val minAng = ((minute + second / 60f) * 6f - 90f) * (PI / 180.0)
    val secAng = (second * 6f - 90f) * (PI / 180.0)

    drawSwordHand(
        cx, cy, hourAng, 62f * u, 7f * u,
        outlineCol = if (nightRed) Color(0xFF991111) else accent,
        lumeCol = if (nightRed) Color(0xFFFF3333) else Color(0xFFDCFFF0)
    )
    drawSwordHand(
        cx, cy, minAng, 92f * u, 5.5f * u,
        outlineCol = if (nightRed) Color(0xFFCC2222) else Color(0xFFD8E2F0),
        lumeCol = if (nightRed) Color(0xFFFF4444) else Color(0xFFE8FFF4)
    )

    // Aviation-red lollipop second hand
    val secCol = if (nightRed) Color(0xFFFF1A1A) else Color(0xFFFF2A44)
    drawLine(
        color = secCol,
        start = Offset(cx - cos(secAng).toFloat() * 24f * u, cy - sin(secAng).toFloat() * 24f * u),
        end = Offset(cx + cos(secAng).toFloat() * 108f * u, cy + sin(secAng).toFloat() * 108f * u),
        strokeWidth = (1.8f * u).coerceAtLeast(0.8f),
        cap = StrokeCap.Round
    )
    drawCircle(
        color = if (nightRed) Color(0xFFFF5555) else Color(0xFFFFF3E0),
        radius = (4f * u).coerceAtLeast(1.4f),
        center = Offset(cx + cos(secAng).toFloat() * 76f * u, cy + sin(secAng).toFloat() * 76f * u)
    )
    drawCircle(
        color = secCol,
        radius = (4f * u).coerceAtLeast(1.4f),
        center = Offset(cx + cos(secAng).toFloat() * 76f * u, cy + sin(secAng).toFloat() * 76f * u),
        style = Stroke(width = (1.2f * u).coerceAtLeast(0.6f))
    )

    // Layered machined center pinion
    drawCircle(color = if (nightRed) Color(0xFF2A0606) else Color(0xFF1E2536), radius = (7f * u).coerceAtLeast(2.2f), center = Offset(cx, cy))
    drawCircle(
        color = if (nightRed) Color(0xFFAA2222) else Color(0xFF90A4AE),
        radius = (7f * u).coerceAtLeast(2.2f),
        center = Offset(cx, cy),
        style = Stroke(width = (1f * u).coerceAtLeast(0.6f))
    )
    drawCircle(color = if (nightRed) Color(0xFFFF3333) else Color(0xFFE0E8F0), radius = (4f * u).coerceAtLeast(1.4f), center = Offset(cx, cy))
    drawCircle(color = accent, radius = (1.5f * u).coerceAtLeast(0.7f), center = Offset(cx, cy))
}

/**
 * 1:1 faithful Canvas replica of XiaoWatch's Digital face (zephyr/src/ui/watch_faces.c: build_face_digital + digital_bg_draw_cb).
 */
private fun DrawScope.drawDigitalFace(
    cx: Float,
    cy: Float,
    r: Float,
    hour24: Int,
    minute: Int,
    second: Int,
    dayOfWeek: String,
    month: String,
    dayNum: Int,
    data: WatchFacePreviewData,
    nightRed: Boolean,
    accent: Color,
    textCol: Color,
    mutedCol: Color,
    dualLabel: String?
) {
    val u = r / 120f
    val arcTrack = if (nightRed) Color(0xFF2A0808) else Color(0xFF132238)
    val arcCut = if (nightRed) Color(0xFF040000) else Color(0xFF050912)
    val rArc = 113f * u
    val arcStroke = (6f * u).coerceAtLeast(1.8f)
    val arcTopLeft = Offset(cx - rArc, cy - rArc)
    val arcSize = Size(rArc * 2f, rArc * 2f)

    // 1. Left Bezel Arc: Steps Goal Progress (135° -> 225°, r = 113u, width 6u)
    drawArc(
        color = arcTrack,
        startAngle = 135f,
        sweepAngle = 90f,
        useCenter = false,
        topLeft = arcTopLeft,
        size = arcSize,
        style = Stroke(width = arcStroke, cap = StrokeCap.Round)
    )
    val stepFrac = (data.steps.toFloat() / data.stepGoal.coerceAtLeast(1)).coerceIn(0f, 1f)
    if (stepFrac > 0f) {
        drawArc(
            color = accent,
            startAngle = 135f,
            sweepAngle = stepFrac * 90f,
            useCenter = false,
            topLeft = arcTopLeft,
            size = arcSize,
            style = Stroke(width = arcStroke, cap = StrokeCap.Round)
        )
    }
    drawArcScaleTicks(cx, cy, 108f * u, 116f * u, 135f, 90f, 4, arcCut, (1.2f * u).coerceAtLeast(0.7f))

    // 2. Right Bezel Arc: Battery Level (315° -> 45°, r = 113u, fills upward from 45°)
    drawArc(
        color = arcTrack,
        startAngle = 315f,
        sweepAngle = 90f,
        useCenter = false,
        topLeft = arcTopLeft,
        size = arcSize,
        style = Stroke(width = arcStroke, cap = StrokeCap.Round)
    )
    val batPct = data.batteryPct.coerceIn(0, 100)
    val batCol = batteryColorFor(batPct, data.charging, nightRed)
    if (batPct > 0) {
        val span = (batPct / 100f) * 90f
        drawArc(
            color = batCol,
            startAngle = 45f - span,
            sweepAngle = span,
            useCenter = false,
            topLeft = arcTopLeft,
            size = arcSize,
            style = Stroke(width = arcStroke, cap = StrokeCap.Round)
        )
    }
    drawArcScaleTicks(cx, cy, 108f * u, 116f * u, 315f, 90f, 4, arcCut, (1.2f * u).coerceAtLeast(0.7f))

    // 3. Top Beveled Calendar Pill (134u x 24u centered at cy - 72u)
    val calW = 134f * u
    val calH = 24f * u
    val calX = cx - calW / 2f
    val calY = cy - 72f * u - calH / 2f
    drawRoundRect(
        brush = Brush.verticalGradient(
            colors = if (nightRed) listOf(Color(0xFF1E0404), Color(0xFF0E0202))
            else listOf(Color(0xFF18233A), Color(0xFF0E1526)),
            startY = calY,
            endY = calY + calH
        ),
        topLeft = Offset(calX, calY),
        size = Size(calW, calH),
        cornerRadius = CornerRadius(12f * u, 12f * u)
    )
    drawRoundRect(
        color = if (nightRed) Color(0xFF4D1010) else Color(0xFF2E4B73),
        topLeft = Offset(calX, calY),
        size = Size(calW, calH),
        cornerRadius = CornerRadius(12f * u, 12f * u),
        style = Stroke(width = (1f * u).coerceAtLeast(0.6f))
    )
    drawCenteredTextMiddle(
        text = "$dayOfWeek  $month $dayNum",
        x = cx,
        centerY = cy - 72f * u,
        sizePx = 12f * u,
        color = accent,
        bold = true,
        letterSpacing = 0.06f
    )

    // Optional Dual TZ overlay (cy - 50u)
    if (dualLabel != null) {
        drawCenteredTextMiddle(
            text = dualLabel,
            x = cx,
            centerY = cy - 50f * u,
            sizePx = 10.5f * u,
            color = accent.copy(alpha = 0.85f),
            bold = false
        )
    }

    // 4. Dead-Centered Massive Tabular DIN Hero Clock ("HH:MM" at cx, cy - 16u)
    val dispHour = if (data.timeFormat12h) {
        when {
            hour24 == 0 -> 12
            hour24 > 12 -> hour24 - 12
            else -> hour24
        }
    } else hour24
    val hm = if (data.timeFormat12h) {
        String.format(Locale.US, "%d:%02d", dispHour, minute)
    } else {
        String.format(Locale.US, "%02d:%02d", dispHour, minute)
    }
    drawCenteredTextMiddle(
        text = hm,
        x = cx,
        centerY = cy - 16f * u,
        sizePx = 48f * u,
        color = textCol,
        bold = true,
        tabular = true
    )

    // 5. Centered AM/PM + Seconds Strip at cy + 24u flanked by thin tactical rules
    val ruleCol = if (nightRed) Color(0xFF4D1010) else Color(0xFF243654)
    val ruleW = 34f * u
    val ruleH = (1.2f * u).coerceAtLeast(0.7f)
    drawRect(
        color = ruleCol,
        topLeft = Offset(cx - 54f * u - ruleW / 2f, cy + 24f * u - ruleH / 2f),
        size = Size(ruleW, ruleH)
    )
    drawRect(
        color = ruleCol,
        topLeft = Offset(cx + 54f * u - ruleW / 2f, cy + 24f * u - ruleH / 2f),
        size = Size(ruleW, ruleH)
    )

    val ampmText = if (data.timeFormat12h) (if (hour24 >= 12) "PM" else "AM") else "24H"
    drawCenteredTextMiddle(
        text = ampmText,
        x = cx - 16f * u,
        centerY = cy + 24f * u,
        sizePx = 12f * u,
        color = if (nightRed) Color(0xFFCC2222) else Color(0xFFFFB300),
        bold = true,
        letterSpacing = 0.06f
    )
    drawCenteredTextMiddle(
        text = String.format(Locale.US, "%02d", second),
        x = cx + 16f * u,
        centerY = cy + 24f * u,
        sizePx = 20f * u,
        color = accent,
        bold = true,
        tabular = true
    )

    // 6. Split Lower Metrics Row (STEPS | vertical divider | POWER)
    val divCol = if (nightRed) Color(0xFF4D1010) else Color(0xFF22334F)
    val divW = (1f * u).coerceAtLeast(0.6f)
    drawRect(
        color = divCol,
        topLeft = Offset(cx - divW / 2f, cy + 58f * u - 15f * u),
        size = Size(divW, 30f * u)
    )

    // Left: accent dot + "STEPS" header + step count value
    drawCircle(
        color = accent,
        radius = (3f * u).coerceAtLeast(1.1f),
        center = Offset(cx - 68f * u, cy + 50f * u)
    )
    drawCenteredTextMiddle(
        text = "STEPS",
        x = cx - 38f * u,
        centerY = cy + 50f * u,
        sizePx = 11f * u,
        color = mutedCol,
        bold = true,
        letterSpacing = 0.06f
    )
    drawCenteredTextMiddle(
        text = formatStepsComma(data.steps),
        x = cx - 44f * u,
        centerY = cy + 68f * u,
        sizePx = 15.5f * u,
        color = textCol,
        bold = true
    )

    // Right: "POWER" header + battery percentage
    drawCenteredTextMiddle(
        text = "POWER",
        x = cx + 44f * u,
        centerY = cy + 50f * u,
        sizePx = 11f * u,
        color = mutedCol,
        bold = true,
        letterSpacing = 0.06f
    )
    val batStr = if (data.batteryPct >= 0) "${data.batteryPct}%" else "--"
    drawCenteredTextMiddle(
        text = batStr,
        x = cx + 44f * u,
        centerY = cy + 68f * u,
        sizePx = 15.5f * u,
        color = batCol,
        bold = true
    )

    // 7. Bottom BLE Sync Pill (78u x 19u centered at cy + 94u)
    val pillW = 78f * u
    val pillH = 19f * u
    val pillX = cx - pillW / 2f
    val pillY = cy + 94f * u - pillH / 2f
    val bleTextCol = if (nightRed) {
        if (data.bleConnected) Color(0xFFFF3333) else Color(0xFF881A1A)
    } else {
        if (data.bleConnected) Color(0xFF00E676) else Color(0xFF6D7E9A)
    }
    val bleBorderCol = if (nightRed) {
        if (data.bleConnected) Color(0xFFCC2222) else Color(0xFF4D1010)
    } else {
        if (data.bleConnected) Color(0xFF00E676) else Color(0xFF263856)
    }
    drawRoundRect(
        color = if (nightRed) Color(0xFF160202) else Color(0xFF101828),
        topLeft = Offset(pillX, pillY),
        size = Size(pillW, pillH),
        cornerRadius = CornerRadius(10f * u, 10f * u)
    )
    drawRoundRect(
        color = bleBorderCol,
        topLeft = Offset(pillX, pillY),
        size = Size(pillW, pillH),
        cornerRadius = CornerRadius(10f * u, 10f * u),
        style = Stroke(width = (1f * u).coerceAtLeast(0.6f))
    )
    drawCenteredTextMiddle(
        text = if (data.bleConnected) "BLE SYNC" else "BLE ADV",
        x = cx,
        centerY = cy + 94f * u,
        sizePx = 10.5f * u,
        color = bleTextCol,
        bold = true
    )
}

private fun DrawScope.drawOrbitalFace(
    cx: Float,
    cy: Float,
    r: Float,
    hour24: Int,
    minute: Int,
    second: Int,
    dayOfWeek: String,
    month: String,
    dayNum: Int,
    data: WatchFacePreviewData,
    nightRed: Boolean,
    accent: Color,
    textCol: Color,
    mutedCol: Color,
    dualLabel: String?
) {
    val u = r / 120f
    val trackCol = if (nightRed) Color(0xFF2A0808) else Color(0xFF122238)
    val arcCut = if (nightRed) Color(0xFF040000) else Color(0xFF040710)
    val borderCol = if (nightRed) Color(0xFF4D1010) else Color(0xFF233859)
    val pillBg = if (nightRed) Color(0xFF120202) else Color(0xFF070C18)

    // 1. Left Steps Arc (r = 107u, 130°..230°, stroke 6u)
    val rSide = 107f * u
    val sideW = (6f * u).coerceAtLeast(1.8f)
    val sideTL = Offset(cx - rSide, cy - rSide)
    val sideSz = Size(rSide * 2f, rSide * 2f)
    val stepFrac = (data.steps.toFloat() / data.stepGoal.coerceAtLeast(1)).coerceIn(0f, 1f)
    drawArc(trackCol, 130f, 100f, false, sideTL, sideSz, style = Stroke(sideW, cap = StrokeCap.Round))
    if (stepFrac > 0f) {
        drawArc(
            if (nightRed) accent else Color(0xFF00E676),
            130f, 100f * stepFrac, false, sideTL, sideSz,
            style = Stroke(sideW, cap = StrokeCap.Round)
        )
    }
    drawArcScaleTicks(cx, cy, 102f * u, 110f * u, 130f, 100f, 4, arcCut, (1.2f * u).coerceAtLeast(0.7f))

    // 2. Right Battery Arc (r = 107u, 310°..50°, fills upward from 50°)
    val batPct = data.batteryPct.coerceIn(0, 100)
    val batCol = batteryColorFor(batPct, data.charging, nightRed)
    drawArc(trackCol, 310f, 100f, false, sideTL, sideSz, style = Stroke(sideW, cap = StrokeCap.Round))
    if (batPct > 0) {
        val span = batPct.toFloat()
        drawArc(batCol, 50f - span, span, false, sideTL, sideSz, style = Stroke(sideW, cap = StrokeCap.Round))
    }
    drawArcScaleTicks(cx, cy, 102f * u, 110f * u, 310f, 100f, 4, arcCut, (1.2f * u).coerceAtLeast(0.7f))

    // 3. Inner Precision 60-tick Chapter Ring (rOut = 92u)
    for (i in 0 until 60) {
        val ang = (i * 6.0 - 90.0) * PI / 180.0
        val cardinal = i % 15 == 0
        val hourMk = i % 5 == 0
        val rOut = 92f * u
        val rIn = (if (cardinal) 80f else if (hourMk) 85f else 89f) * u
        val col = when {
            cardinal -> accent
            hourMk -> if (nightRed) Color(0xFF992020) else Color(0xFFB0C4DE)
            else -> if (nightRed) Color(0xFF3D0A0A) else Color(0xFF2A3B5C)
        }
        val w = (if (cardinal) 3f else if (hourMk) 2f else 1f) * u
        drawLine(
            color = col,
            start = Offset(cx + cos(ang).toFloat() * rIn, cy + sin(ang).toFloat() * rIn),
            end = Offset(cx + cos(ang).toFloat() * rOut, cy + sin(ang).toFloat() * rOut),
            strokeWidth = w.coerceAtLeast(0.6f)
        )
    }

    // 12 o'clock glowing diamond index (cy - 91u)
    val diamond = Path().apply {
        moveTo(cx, cy - 98f * u)
        lineTo(cx + 5f * u, cy - 91f * u)
        lineTo(cx, cy - 84f * u)
        lineTo(cx - 5f * u, cy - 91f * u)
        close()
    }
    drawPath(diamond, color = accent)

    // Top recessed date pill (94u x 18u at cy - 59u)
    val dpW = 94f * u
    val dpH = 18f * u
    drawRoundRect(
        color = pillBg,
        topLeft = Offset(cx - dpW / 2f, cy - 59f * u - dpH / 2f),
        size = Size(dpW, dpH),
        cornerRadius = CornerRadius(9f * u, 9f * u)
    )
    drawRoundRect(
        color = borderCol,
        topLeft = Offset(cx - dpW / 2f, cy - 59f * u - dpH / 2f),
        size = Size(dpW, dpH),
        cornerRadius = CornerRadius(9f * u, 9f * u),
        style = Stroke(width = (1f * u).coerceAtLeast(0.6f))
    )
    drawCenteredTextMiddle(
        text = "$dayOfWeek $month $dayNum",
        x = cx,
        centerY = cy - 59f * u,
        sizePx = 10.5f * u,
        color = if (nightRed) accent else Color(0xFFFFD54F),
        bold = true,
        letterSpacing = 0.04f
    )

    // Compact matched weather pill (70u x 22u at cy - 34u)
    val wpW = 70f * u
    val wpH = 22f * u
    drawRoundRect(
        color = pillBg,
        topLeft = Offset(cx - wpW / 2f, cy - 34f * u - wpH / 2f),
        size = Size(wpW, wpH),
        cornerRadius = CornerRadius(11f * u, 11f * u)
    )
    drawRoundRect(
        color = borderCol,
        topLeft = Offset(cx - wpW / 2f, cy - 34f * u - wpH / 2f),
        size = Size(wpW, wpH),
        cornerRadius = CornerRadius(11f * u, 11f * u),
        style = Stroke(width = (1f * u).coerceAtLeast(0.6f))
    )
    drawCenteredTextMiddle(
        text = data.weatherTempStr,
        x = cx,
        centerY = cy - 34f * u,
        sizePx = 13f * u,
        color = if (nightRed) textCol else Color(0xFFE8EEF5),
        bold = true
    )

    // BLE dot at 9 o'clock (cx - 46u)
    val bleDotBg = if (nightRed) {
        if (data.bleConnected) Color(0xFFFF3333) else Color(0xFF4D1010)
    } else {
        if (data.bleConnected) Color(0xFF00E676) else Color(0xFF3B4E6B)
    }
    drawCircle(color = bleDotBg, radius = (5f * u).coerceAtLeast(1.8f), center = Offset(cx - 46f * u, cy))
    drawCircle(
        color = if (nightRed) Color(0xFF2A0606) else Color(0xFF1D2F4D),
        radius = (5f * u).coerceAtLeast(1.8f),
        center = Offset(cx - 46f * u, cy),
        style = Stroke(width = (1.6f * u).coerceAtLeast(0.7f))
    )

    // Steps readout at 3 o'clock (cx + 44u)
    drawCenteredTextMiddle(
        text = formatStepsCompact(data.steps),
        x = cx + 44f * u,
        centerY = cy,
        sizePx = 11.5f * u,
        color = accent,
        bold = true
    )

    // Dual TZ overlay (cy + 26u)
    if (dualLabel != null) {
        drawCenteredTextMiddle(
            text = dualLabel,
            x = cx,
            centerY = cy + 26f * u,
            sizePx = 9.5f * u,
            color = mutedCol,
            bold = false
        )
    }

    // Battery readout inside lower inner dial (cy + 48u)
    val batStr = if (data.batteryPct >= 0) "${data.batteryPct}%" else "--"
    drawCenteredTextMiddle(
        text = batStr,
        x = cx,
        centerY = cy + 48f * u,
        sizePx = 13f * u,
        color = batCol,
        bold = true
    )

    // Outer Live Seconds Telemetry Sweep Arc (r = 117u, 270° clockwise) + orbital pip (r = 115u)
    if (second > 0) {
        val rSec = 117f * u
        drawArc(
            color = accent,
            startAngle = 270f,
            sweepAngle = second * 6f,
            useCenter = false,
            topLeft = Offset(cx - rSec, cy - rSec),
            size = Size(rSec * 2f, rSec * 2f),
            style = Stroke(width = (3f * u).coerceAtLeast(1f), cap = StrokeCap.Round)
        )
    }
    val secAng = (second * 6f - 90f) * (PI / 180.0)
    val pipCenter = Offset(cx + cos(secAng).toFloat() * 115f * u, cy + sin(secAng).toFloat() * 115f * u)
    drawCircle(color = textCol, radius = (3f * u).coerceAtLeast(1.2f), center = pipCenter)
    drawCircle(color = accent, radius = (3f * u).coerceAtLeast(1.2f), center = pipCenter, style = Stroke(width = (1f * u).coerceAtLeast(0.6f)))

    // 3D Faceted Dauphine Hands (hour = 54u, min = 82u)
    val hourAng = (((hour24 % 12) + minute / 60f) * 30f - 90f) * (PI / 180.0)
    val minAng = ((minute + second / 60f) * 6f - 90f) * (PI / 180.0)
    drawDauphineHand(
        cx, cy, hourAng, 54f * u, 7f * u,
        brightCol = if (nightRed) Color(0xFFFF3333) else Color(0xFFF2F7FF),
        shadeCol = if (nightRed) Color(0xFF881414) else Color(0xFF4F658A)
    )
    drawDauphineHand(
        cx, cy, minAng, 82f * u, 5f * u,
        brightCol = if (nightRed) Color(0xFFFF4444) else Color(0xFFFFFFFF),
        shadeCol = if (nightRed) Color(0xFF991818) else Color(0xFF5E78A3)
    )

    // Precision Second Hand + machined jewel pinion
    drawLine(
        color = if (nightRed) Color(0xFFFF1A1A) else Color(0xFFFF5722),
        start = Offset(cx - cos(secAng).toFloat() * 22f * u, cy - sin(secAng).toFloat() * 22f * u),
        end = Offset(cx + cos(secAng).toFloat() * 90f * u, cy + sin(secAng).toFloat() * 90f * u),
        strokeWidth = (1.6f * u).coerceAtLeast(0.8f),
        cap = StrokeCap.Round
    )
    drawCircle(color = if (nightRed) Color(0xFF240404) else Color(0xFF0B1324), radius = (8f * u).coerceAtLeast(2.4f), center = Offset(cx, cy))
    drawCircle(
        color = if (nightRed) Color(0xFFAA2222) else Color(0xFF8FA8CC),
        radius = (8f * u).coerceAtLeast(2.4f),
        center = Offset(cx, cy),
        style = Stroke(width = (1.8f * u).coerceAtLeast(0.7f))
    )
    drawCircle(color = accent, radius = (3f * u).coerceAtLeast(1.1f), center = Offset(cx, cy))
}

private fun DrawScope.drawSwordHand(
    cx: Float,
    cy: Float,
    angleRad: Double,
    length: Float,
    halfWidth: Float,
    outlineCol: Color,
    lumeCol: Color
) {
    val dx = cos(angleRad).toFloat()
    val dy = sin(angleRad).toFloat()
    val px = -dy
    val py = dx

    val tail = -length * 0.18f
    val shoulder = length * 0.68f

    val path = Path().apply {
        moveTo(cx + dx * tail + px * (halfWidth * 0.45f), cy + dy * tail + py * (halfWidth * 0.45f))
        lineTo(cx + dx * shoulder + px * halfWidth, cy + dy * shoulder + py * halfWidth)
        lineTo(cx + dx * length, cy + dy * length)
        lineTo(cx + dx * shoulder - px * halfWidth, cy + dy * shoulder - py * halfWidth)
        lineTo(cx + dx * tail - px * (halfWidth * 0.45f), cy + dy * tail - py * (halfWidth * 0.45f))
        close()
    }
    drawPath(path, color = outlineCol)

    val lumePath = Path().apply {
        val hw = halfWidth * 0.50f
        moveTo(cx + dx * (length * 0.14f) + px * hw, cy + dy * (length * 0.14f) + py * hw)
        lineTo(cx + dx * (length * 0.66f) + px * hw, cy + dy * (length * 0.66f) + py * hw)
        lineTo(cx + dx * (length * 0.86f), cy + dy * (length * 0.86f))
        lineTo(cx + dx * (length * 0.66f) - px * hw, cy + dy * (length * 0.66f) - py * hw)
        lineTo(cx + dx * (length * 0.14f) - px * hw, cy + dy * (length * 0.14f) - py * hw)
        close()
    }
    drawPath(lumePath, color = lumeCol)
}

private fun DrawScope.drawDauphineHand(
    cx: Float,
    cy: Float,
    angleRad: Double,
    length: Float,
    halfWidth: Float,
    brightCol: Color,
    shadeCol: Color
) {
    val dx = cos(angleRad).toFloat()
    val dy = sin(angleRad).toFloat()
    val px = -dy
    val py = dx
    val base = length * 0.16f

    val leftFacet = Path().apply {
        moveTo(cx - dx * base, cy - dy * base)
        lineTo(cx + px * halfWidth, cy + py * halfWidth)
        lineTo(cx + dx * length, cy + dy * length)
        close()
    }
    val rightFacet = Path().apply {
        moveTo(cx - dx * base, cy - dy * base)
        lineTo(cx - px * halfWidth, cy - py * halfWidth)
        lineTo(cx + dx * length, cy + dy * length)
        close()
    }
    drawPath(leftFacet, color = brightCol)
    drawPath(rightFacet, color = shadeCol)
}

private fun DrawScope.drawCenteredTextMiddle(
    text: String,
    x: Float,
    centerY: Float,
    sizePx: Float,
    color: Color,
    bold: Boolean,
    letterSpacing: Float = 0f,
    tabular: Boolean = false
) {
    drawIntoCanvas { canvas ->
        val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            this.color = color.toArgb()
            this.textSize = sizePx.coerceAtLeast(4f)
            this.textAlign = Paint.Align.CENTER
            this.typeface = if (bold) Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD) else Typeface.SANS_SERIF
            if (letterSpacing != 0f) {
                this.letterSpacing = letterSpacing
            }
            if (tabular) {
                this.fontFeatureSettings = "tnum"
            }
        }
        val fm = paint.fontMetrics
        val baseline = centerY - (fm.ascent + fm.descent) / 2f
        canvas.nativeCanvas.drawText(text, x, baseline, paint)
    }
}

@Preview(showBackground = true, backgroundColor = 0xFF0B0F14)
@Composable
private fun WatchFacesRowPreview() {
    Row(horizontalArrangement = Arrangement.spacedBy(12.dp), modifier = Modifier.padding(12.dp)) {
        WatchFacePreview(WatchFacePreviewData(faceIndex = 0, accentTheme = 0), sizeDp = 104.dp, liveTick = false)
        WatchFacePreview(WatchFacePreviewData(faceIndex = 1, accentTheme = 1), sizeDp = 104.dp, liveTick = false)
        WatchFacePreview(WatchFacePreviewData(faceIndex = 2, accentTheme = 2), sizeDp = 104.dp, liveTick = false)
    }
}

@Preview(showBackground = true, backgroundColor = 0xFF0B0F14)
@Composable
private fun WatchFacesNightRedPreview() {
    Row(horizontalArrangement = Arrangement.spacedBy(12.dp), modifier = Modifier.padding(12.dp)) {
        WatchFacePreview(WatchFacePreviewData(faceIndex = 0, nightRedMode = 2), sizeDp = 104.dp, liveTick = false)
        WatchFacePreview(WatchFacePreviewData(faceIndex = 1, nightRedMode = 2), sizeDp = 104.dp, liveTick = false)
        WatchFacePreview(WatchFacePreviewData(faceIndex = 2, nightRedMode = 2), sizeDp = 104.dp, liveTick = false)
    }
}
