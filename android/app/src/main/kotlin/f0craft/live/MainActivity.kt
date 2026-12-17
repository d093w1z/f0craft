package f0craft.live

import android.Manifest.permission.RECORD_AUDIO
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.provider.Settings
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts.RequestPermission
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.core.content.IntentCompat

/** Activity.display needs Android 11. */
@Suppress("DEPRECATION") internal val android.app.Activity.screenNow: android.view.Display get() = windowManager.defaultDisplay

class MainActivity : ComponentActivity() {
    private lateinit var live: Live
    private var allowed by mutableStateOf(false)
    private val ask = registerForActivityResult(RequestPermission()) { ok ->
        allowed = ok
        if (ok) live.open()
        // Refused for good, so Android didn't even ask: only its settings can change that.
        else if (!shouldShowRequestPermissionRationale(RECORD_AUDIO))
            startActivity(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", packageName, null)))
    }

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        enableEdgeToEdge()
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)  // hands are on the instrument
        // The screen's fastest mode: less waiting between hearing and seeing.
        screenNow.supportedModes.filter { it.physicalWidth == screenNow.mode.physicalWidth }.maxByOrNull { it.refreshRate }
            ?.let { m -> window.attributes = window.attributes.apply { preferredDisplayModeId = m.modeId } }
        live = Live(applicationContext)
        setContent { F0CraftTheme(live.highContrast) { App(live, allowed) { ask.launch(RECORD_AUDIO) } } }
        if (state == null) open(intent)
    }
    override fun onNewIntent(intent: Intent) { super.onNewIntent(intent); open(intent) }

    /** A song that another app shares, or opens with this one. */
    private fun open(i: Intent) {
        val uri = when (i.action) {
            Intent.ACTION_VIEW -> i.data
            Intent.ACTION_SEND -> IntentCompat.getParcelableExtra(i, Intent.EXTRA_STREAM, Uri::class.java)
            else -> null
        }
        if (uri?.scheme == "content") live.import(uri)  // never a file: path, which could name one of the app's own
    }

    override fun onStart() { super.onStart(); allowed = live.allowed; live.open(); live.watch(true) }
    override fun onStop() { live.watch(false); live.close(); super.onStop() }
}

enum class Tab(val label: String) { PLAY("Play"), SONGS("Songs"), TAKES("Takes"), TOOLS("Tools"), SETUP("Setup") }

@Composable
fun App(live: Live, allowed: Boolean, ask: () -> Unit) {
    val c = LocalColours.current
    val tab = live.tab
    LaunchedEffect(Unit) { while (true) withFrameNanos { live.frame() } }
    Column(Modifier.fillMaxSize().background(c.app).safeDrawingPadding()) {
        Box(Modifier.weight(1f).fillMaxWidth()) {
            if (!allowed) Permission(ask)
            else if (!live.welcomed && live.server == null) Welcome(live)
            else when (tab) {
                Tab.PLAY -> PlayScreen(live)
                Tab.TAKES -> TakesScreen(live)
                Tab.SONGS -> SongsScreen(live)
                Tab.TOOLS -> ToolsScreen(live)
                Tab.SETUP -> SetupScreen(live)
            }
        }
        // While a song plays its notes have the whole screen, and no tab can be hit by accident.
        if (live.doing == Live.SONG && tab == Tab.SONGS || allowed && !live.welcomed && live.server == null) return@Column
        live.problem?.let { Text(it, Modifier.fillMaxWidth().background(c.panel).padding(16.dp, 10.dp), color = c.error) }
        Row(Modifier.fillMaxWidth().background(c.panel).selectableGroup()) {
            for (t in Tab.entries) {
                val on = t == tab
                Column(Modifier.weight(1f).heightIn(min = 56.dp).selectable(on, role = Role.Tab) { live.tab = t }, horizontalAlignment = Alignment.CenterHorizontally) {
                    Box(Modifier.fillMaxWidth().height(3.dp).background(if (on) c.select else c.panel))
                    Box(Modifier.weight(1f, fill = false).padding(vertical = 14.dp)) {
                        Text(t.label, color = if (on) c.text else c.muted, fontSize = 14.sp, maxLines = 1, softWrap = false)
                    }
                }
            }
        }
    }
}
