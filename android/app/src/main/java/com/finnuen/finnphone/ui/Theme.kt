package com.finnuen.finnphone.ui

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color

// The palette, taken from the app icon: one light blue on a deep blue-grey
// ground. Every colour the phone draws comes from here, so it matches the
// window on the computer.
private val Scheme = darkColorScheme(
    primary = Color(0xFF7FB2FF),
    onPrimary = Color(0xFF08111F),
    primaryContainer = Color(0xFF1B3358),
    onPrimaryContainer = Color(0xFFD6E6FF),
    secondary = Color(0xFF9CC6FF),
    onSecondary = Color(0xFF08111F),
    tertiary = Color(0xFF6FD3A1),
    onTertiary = Color(0xFF06231A),
    background = Color(0xFF0F1724),
    onBackground = Color(0xFFE8EFFA),
    surface = Color(0xFF131E2C),
    onSurface = Color(0xFFE8EFFA),
    surfaceVariant = Color(0xFF1C2A3D),
    onSurfaceVariant = Color(0xFFA9BBD4),
    // Material derives these from the hue otherwise, which lands on a purple
    // grey; pinning them keeps every card on the same blue.
    surfaceContainerLowest = Color(0xFF0B1220),
    surfaceContainerLow = Color(0xFF101A28),
    surfaceContainer = Color(0xFF131E2C),
    surfaceContainerHigh = Color(0xFF1A2637),
    surfaceContainerHighest = Color(0xFF202E42),
    inverseSurface = Color(0xFFE8EFFA),
    inverseOnSurface = Color(0xFF101A28),
    outline = Color(0xFF2C405C),
    outlineVariant = Color(0xFF22334A),
    error = Color(0xFFFF8A8A),
    onError = Color(0xFF2A0D10),
    errorContainer = Color(0xFF4A1F24),
    onErrorContainer = Color(0xFFFFD9D9),
)

@Composable
fun FinnPhoneTheme(content: @Composable () -> Unit) {
  MaterialTheme(colorScheme = Scheme, content = content)
}
