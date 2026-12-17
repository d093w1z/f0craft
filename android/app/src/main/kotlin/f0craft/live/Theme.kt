package f0craft.live

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Typography
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.colorspace.ColorSpaces
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.Font
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.sp
import kotlin.math.cos
import kotlin.math.sin

// The desktop's colours (ui/src/index.css): neutral controls; colour is what was heard and played. Of the
// controls only the two that start something have one: green plays, red records. [Colours.due] is a note still to be played.

private fun oklch(l: Double, c: Double, h: Double): Color = Math.toRadians(h).let {
    Color(l.toFloat(), (c * cos(it)).toFloat(), (c * sin(it)).toFloat(), 1f, ColorSpaces.Oklab).convert(ColorSpaces.Srgb)
}

class Colours(
    val app: Color, val panel: Color, val raised: Color, val strong: Color, val line: Color, val control: Color, val muted: Color, val text: Color,
    val steady: Color, val vibrato: Color, val bend: Color, val error: Color, val select: Color, val play: Color, val record: Color, val due: Color,
)

val DARK = Colours(
    app = oklch(0.17, 0.006, 260.0), panel = oklch(0.21, 0.006, 260.0), raised = oklch(0.25, 0.007, 260.0), strong = oklch(0.33, 0.009, 260.0),
    line = oklch(0.33, 0.009, 260.0), control = oklch(0.53, 0.011, 260.0), muted = oklch(0.72, 0.012, 260.0), text = oklch(0.94, 0.005, 260.0),
    steady = oklch(0.77, 0.14, 85.0), vibrato = oklch(0.79, 0.11, 220.0), bend = oklch(0.68, 0.16, 10.0), error = oklch(0.78, 0.12, 50.0),
    select = oklch(0.70, 0.14, 250.0), play = oklch(0.72, 0.17, 145.0), record = oklch(0.63, 0.22, 25.0), due = oklch(0.85, 0.008, 260.0),
)
val HIGH_CONTRAST = Colours(
    app = oklch(0.08, 0.0, 0.0), panel = oklch(0.12, 0.0, 0.0), raised = oklch(0.17, 0.0, 0.0), strong = oklch(0.17, 0.0, 0.0),
    line = oklch(0.62, 0.0, 0.0), control = oklch(0.70, 0.0, 0.0), muted = oklch(0.88, 0.0, 0.0), text = oklch(1.0, 0.0, 0.0),
    steady = oklch(0.86, 0.16, 90.0), vibrato = oklch(0.86, 0.12, 215.0), bend = oklch(0.76, 0.18, 10.0), error = oklch(0.85, 0.14, 55.0),
    select = oklch(0.80, 0.15, 250.0), play = oklch(0.80, 0.19, 145.0), record = oklch(0.72, 0.19, 25.0), due = oklch(1.0, 0.0, 0.0),
)

val LocalColours = staticCompositionLocalOf { DARK }
val FONT = FontFamily(Font(R.font.atkinson_regular), Font(R.font.atkinson_bold, FontWeight.Bold))

@Composable
fun F0CraftTheme(highContrast: Boolean, content: @Composable () -> Unit) {
    val c = if (highContrast) HIGH_CONTRAST else DARK
    val text = TextStyle(fontFamily = FONT, fontFeatureSettings = "tnum")
    MaterialTheme(
        colorScheme = darkColorScheme(
            primary = c.select, onPrimary = c.app, background = c.app, onBackground = c.text, surface = c.panel, onSurface = c.text,
            surfaceVariant = c.raised, onSurfaceVariant = c.muted, surfaceContainer = c.raised, surfaceContainerHigh = c.raised,
            surfaceContainerHighest = c.raised, outline = c.control, outlineVariant = c.line, secondaryContainer = c.strong, onSecondaryContainer = c.text,
        ),
        typography = Typography(
            bodyLarge = text.copy(fontSize = 18.sp, lineHeight = 26.sp), bodyMedium = text.copy(fontSize = 16.sp, lineHeight = 23.sp),
            labelLarge = text.copy(fontSize = 17.sp, fontWeight = FontWeight.Bold), titleLarge = text.copy(fontSize = 22.sp, lineHeight = 28.sp, fontWeight = FontWeight.Bold),
        ),
    ) { CompositionLocalProvider(LocalColours provides c, androidx.compose.material3.LocalContentColor provides c.text, content = content) }
}
