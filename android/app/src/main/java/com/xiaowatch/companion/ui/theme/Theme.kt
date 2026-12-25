package com.xiaowatch.companion.ui.theme

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Typography
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.sp

object XiaoColors {
    val Background = Color(0xFF0B0F14)
    val Surface = Color(0xFF131922)
    val SurfaceElevated = Color(0xFF1B2431)
    val Border = Color(0xFF253244)
    val TextPrimary = Color(0xFFF0F6FC)
    val TextSecondary = Color(0xFF8B9AB0)

    // Matching XiaoWatch firmware accent themes (0..4)
    val Cyan = Color(0xFF00D4FF)
    val Amber = Color(0xFFFFB020)
    val Emerald = Color(0xFF22C55E)
    val Crimson = Color(0xFFEF4444)
    val Ice = Color(0xFF93C5FD)

    val Accents = listOf(
        Cyan to "Cyan",
        Amber to "Amber",
        Emerald to "Emerald",
        Crimson to "Crimson",
        Ice to "Ice"
    )
}

private val XiaoDarkScheme = darkColorScheme(
    primary = XiaoColors.Cyan,
    onPrimary = Color(0xFF001C24),
    secondary = XiaoColors.Amber,
    onSecondary = Color(0xFF241600),
    tertiary = XiaoColors.Emerald,
    background = XiaoColors.Background,
    onBackground = XiaoColors.TextPrimary,
    surface = XiaoColors.Surface,
    onSurface = XiaoColors.TextPrimary,
    surfaceVariant = XiaoColors.SurfaceElevated,
    onSurfaceVariant = XiaoColors.TextSecondary,
    outline = XiaoColors.Border,
    error = XiaoColors.Crimson
)

private val XiaoTypography = Typography(
    headlineLarge = TextStyle(
        fontSize = 30.sp,
        fontWeight = FontWeight.Bold,
        color = XiaoColors.TextPrimary,
        fontFeatureSettings = "tnum"
    ),
    headlineSmall = TextStyle(
        fontSize = 20.sp,
        fontWeight = FontWeight.SemiBold,
        color = XiaoColors.TextPrimary
    ),
    titleMedium = TextStyle(
        fontSize = 15.sp,
        fontWeight = FontWeight.SemiBold,
        color = XiaoColors.TextPrimary
    ),
    bodyMedium = TextStyle(
        fontSize = 13.sp,
        color = XiaoColors.TextPrimary
    ),
    bodySmall = TextStyle(
        fontSize = 12.sp,
        color = XiaoColors.TextSecondary
    ),
    labelSmall = TextStyle(
        fontSize = 11.sp,
        fontWeight = FontWeight.Medium,
        fontFamily = FontFamily.SansSerif,
        color = XiaoColors.TextSecondary
    )
)

@Composable
fun XiaoWatchTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = XiaoDarkScheme,
        typography = XiaoTypography,
        content = content
    )
}
