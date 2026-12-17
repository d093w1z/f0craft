package f0craft.live

import android.text.format.DateUtils
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.drawIntoCanvas
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.delay
import kotlin.math.ceil
import kotlin.math.floor
import kotlin.math.max
import kotlin.math.roundToInt

// --- pieces ---

@Composable internal fun Muted(text: String, modifier: Modifier = Modifier) = Text(text, modifier, color = LocalColours.current.muted)

/** [fill]: the one thing a screen is for, e.g. green to play. Everything else stays grey. */
@Composable
internal fun Act(label: String, modifier: Modifier = Modifier, enabled: Boolean = true, fill: Color? = null, onClick: () -> Unit) {
    val c = LocalColours.current
    Button(onClick, modifier.heightIn(min = if (fill != null) 60.dp else 52.dp), enabled, RoundedCornerShape(8.dp),
        ButtonDefaults.buttonColors(fill ?: c.strong, if (fill != null) c.app else c.text, c.panel, c.muted), contentPadding = PaddingValues(16.dp, 8.dp),
        border = if (fill != null && enabled) null else androidx.compose.foundation.BorderStroke(1.dp, c.control)) { Text(label, textAlign = TextAlign.Center) }
}

@Composable internal fun Heading(text: String) = Text(text, Modifier.padding(top = 14.dp), style = MaterialTheme.typography.titleLarge)

/** One choice of several; the chosen one is outlined and raised, not only coloured. */
@Composable
internal fun Choice(label: String, on: Boolean, modifier: Modifier = Modifier, onClick: () -> Unit) {
    val c = LocalColours.current
    Box(modifier.heightIn(min = 48.dp).clip(RoundedCornerShape(8.dp)).background(if (on) c.strong else c.app)
        .border(if (on) 2.dp else 1.dp, if (on) c.select else c.line, RoundedCornerShape(8.dp))
        .selectable(on, role = Role.RadioButton, onClick = onClick).padding(horizontal = 14.dp, vertical = 10.dp), Alignment.Center) {
        Text(label, color = if (on) c.text else c.muted, fontWeight = if (on) FontWeight.Bold else null, textAlign = TextAlign.Center)
    }
}

/** Text as large as the room it has, whatever the phone's text size: it is read from a music stand. */
@Composable
private fun Huge(text: AnnotatedString, height: Dp, color: Color, modifier: Modifier = Modifier) {
    val size = with(LocalDensity.current) { (height * 0.8f).toSp() }
    Box(modifier.height(height).fillMaxWidth(), Alignment.Center) {
        Text(text, color = color, maxLines = 1, softWrap = false, style = TextStyle(fontFamily = FONT, fontWeight = FontWeight.Bold, fontSize = size, lineHeight = size))
    }
}

private fun noteText(midi: Int) = buildAnnotatedString { append(letter(midi)); withStyle(SpanStyle(fontSize = androidx.compose.ui.unit.TextUnit(0.5f, androidx.compose.ui.unit.TextUnitType.Em))) { append("${octave(midi)}") } }

/** 50 cents flat to 50 sharp; the bar in the middle is "in tune". */
@Composable
private fun CentsMeter(cents: Double?, sounding: Boolean, modifier: Modifier = Modifier) {
    val c = LocalColours.current
    Canvas(modifier.fillMaxWidth().height(56.dp).semantics { contentDescription = cents?.let(::offBy) ?: "no note" }) {
        fun x(v: Double) = (size.width * (0.5 + v.coerceIn(-50.0, 50.0) / 108)).toFloat()
        val mid = size.height / 2
        val inTune = cents != null && kotlin.math.abs(cents) <= IN_TUNE + 0.5
        drawRect(if (inTune && sounding) c.steady.copy(alpha = 0.45f) else c.strong, Offset(x(-IN_TUNE.toDouble()), 6f), Size(x(IN_TUNE.toDouble()) - x(-IN_TUNE.toDouble()), size.height - 12f))
        for (v in -50..50 step 10) {
            val h = if (v % 50 == 0) 0.35f else 0.18f
            drawLine(c.control, Offset(x(v.toDouble()), mid - size.height * h), Offset(x(v.toDouble()), mid + size.height * h), 2.dp.toPx())
        }
        if (cents != null) drawLine(if (sounding) c.steady else c.muted, Offset(x(cents), 0f), Offset(x(cents), size.height), 6.dp.toPx(), StrokeCap.Round)
    }
}

/** The pitch of the last seconds. */
@Composable
private fun Trail(live: Live, modifier: Modifier = Modifier) {
    val c = LocalColours.current
    var centre by remember { mutableFloatStateOf(60f) }
    val paint = remember { android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG).apply { textAlign = android.graphics.Paint.Align.RIGHT } }
    Canvas(modifier.clipToBounds().semantics { contentDescription = "The pitch of the last ${Live.TRAIL_SECONDS} seconds" }) {
        val now = live.clock  // read here: a new moment draws again
        val notes = live.trail.filterNotNull().filter { it.settled }
        val lo0 = notes.minOfOrNull { it.midi }?.toFloat() ?: centre
        val hi0 = notes.maxOfOrNull { it.midi }?.toFloat() ?: centre
        val middle = (lo0 + hi0) / 2
        centre = if (kotlin.math.abs(middle - centre) > 5) middle else centre + (middle - centre) * 0.1f  // a jump at once, small moves calmly
        val span = max(10f, hi0 - lo0 + 3)
        val gutter = 44.dp.toPx()
        fun y(m: Float) = (centre + span / 2 - m) / span * size.height
        fun x(s: Long) = gutter + (1 - (now - s) / (Live.TRAIL_SECONDS * Live.RATE).toFloat()) * (size.width - gutter)
        paint.color = android.graphics.Color.argb(c.muted.alpha, c.muted.red, c.muted.green, c.muted.blue)
        paint.textSize = 15.dp.toPx()
        for (m in ceil(centre - span / 2).toInt()..floor(centre + span / 2).toInt()) {
            drawLine(c.line, Offset(gutter, y(m.toFloat())), Offset(size.width, y(m.toFloat())), if (m % 12 == 0) 2f else 1f)
            if (m % 12 !in setOf(1, 3, 6, 8, 10) && size.height / span > 5.dp.toPx() || m % 12 == 0)
                drawIntoCanvas { it.nativeCanvas.drawText(noteName(m), gutter - 8.dp.toPx(), y(m.toFloat()) + paint.textSize * 0.35f, paint) }
        }
        var last: Heard? = null
        for (h in live.trail.toList()) {
            val a = last
            last = if (h != null && h.settled) h else null
            if (h == null || a == null || !h.settled || h.sample - a.sample > Live.RATE / 10 || x(a.sample) < gutter) continue
            val colour = when { h.state.startsWith("bend") -> c.bend; h.state == "vibrato" -> c.vibrato; else -> c.steady }
            drawLine(colour, Offset(x(a.sample), y(a.midi.toFloat())), Offset(x(h.sample), y(h.midi.toFloat())), 6.dp.toPx(), StrokeCap.Round)
        }
    }
}

// --- the first thing seen ---

@Composable
fun Permission(ask: () -> Unit) = Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(24.dp), Arrangement.spacedBy(16.dp, Alignment.CenterVertically)) {
    Text("F0Craft listens while you play", style = MaterialTheme.typography.titleLarge)
    Text("It needs the microphone to show your notes, to tune and to check your timing.")
    Text("It listens only while it is on the screen, and nothing it hears leaves this phone.")
    Act("Allow the microphone", onClick = ask)
}

// --- play ---

@Composable
fun PlayScreen(live: Live) {
    LaunchedEffect(Unit) { live.listen(live.kind) }
    var choosing by rememberSaveable { mutableStateOf(false) }
    if (choosing) return InstrumentChoice(live) { choosing = false }
    BoxWithConstraints(Modifier.fillMaxSize().padding(16.dp, 12.dp)) {
        val c = LocalColours.current
        val wide = maxWidth > maxHeight
        val big = if (wide) maxHeight * 0.24f else minOf(maxWidth * 0.42f, maxHeight * 0.27f)
        val top = @Composable {
            val recording = live.doing == Live.TAKE
            Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(8.dp)) {
                Act(live.kind.label + if (live.kind == Kind.HARMONICA) " in ${pretty(live.key)}" else "", Modifier.weight(1f).height(60.dp), !recording) { choosing = true }
                Act(if (recording) "■ Stop ${minutes(live.elapsed)}" else "● Record", Modifier.height(60.dp), live.running, c.record) { if (recording) live.stop() else live.record() }
            }
        }
        val now = @Composable {
            when (live.kind) {
                Kind.KEYBOARD -> Keys(live, big)
                Kind.CHORDS -> ChordNow(live, big)
                else -> NoteNow(live, big, wide)
            }
        }
        val below = @Composable { m: Modifier -> if (live.kind != Kind.CHORDS && live.kind != Kind.KEYBOARD) Trail(live, m.fillMaxWidth()) else Spacer(m) }
        if (wide) Row(horizontalArrangement = Arrangement.spacedBy(16.dp)) {
            Column(Modifier.weight(1f).fillMaxHeight().verticalScroll(rememberScrollState()), Arrangement.spacedBy(6.dp)) { top(); now() }
            if (live.kind != Kind.CHORDS && live.kind != Kind.KEYBOARD) below(Modifier.weight(1f).fillMaxHeight())
        } else Column(Modifier.fillMaxSize(), Arrangement.spacedBy(12.dp)) { top(); now(); below(Modifier.weight(1f)) }
    }
}

@Composable
private fun NoteNow(live: Live, big: Dp, low: Boolean) = Column(horizontalAlignment = Alignment.CenterHorizontally) {
    val c = LocalColours.current
    val h = live.heard
    val sure = live.sounding && h?.settled == true
    val harp = h?.harp
    if (h == null) Box(Modifier.height(big).fillMaxWidth(), Alignment.Center) { Muted(live.kind.hint) }
    else Row(verticalAlignment = Alignment.CenterVertically) {
        // Not sure yet, or over: the same note, greyed.
        Huge(noteText(h.midi.roundToInt()), big, if (sure) c.text else c.muted, Modifier.weight(1f))
        if (harp != null) Huge(AnnotatedString(harpTab(harp.hole, harp.draw, harp.bend)), big * 0.8f, if (sure) c.text else c.muted, Modifier.weight(1f))
    }
    CentsMeter(h?.let { live.steadyCents.takeIf { live.steadyMidi != null } }, live.sounding)
    Text(if (live.steadyMidi == null || h == null) "" else offBy(live.steadyCents), color = if (live.sounding) c.text else c.muted, style = MaterialTheme.typography.titleLarge)
    if (live.kind == Kind.HARMONICA) {
        HarpHoles(harp, sure, low)
        Text(when { harp == null -> ""
            harp.bend == 0 -> "Hole ${harp.hole}, ${if (harp.draw) "draw" else "blow"}"
            else -> "Hole ${harp.hole}, ${if (harp.draw) "draw" else "blow"}, bent ${-harp.bend} half step${if (harp.bend < -1) "s" else ""}" } +
            if (harp?.unsure == true) " (another hole plays this too)" else "", color = c.muted)
    }
}

/** [low]: there is no room for arrows above and below the numbers; the line under them says which way to breathe. */
@Composable
private fun HarpHoles(now: Harp?, sure: Boolean, low: Boolean) = Row(Modifier.fillMaxWidth().padding(vertical = if (low) 2.dp else 8.dp), Arrangement.spacedBy(3.dp)) {
    val c = LocalColours.current
    for (hole in 1..10) {
        val on = now?.hole == hole
        val back = when { !on -> c.raised; !sure -> c.strong; now!!.bend < 0 -> c.bend; else -> c.steady }
        Column(Modifier.weight(1f).clip(RoundedCornerShape(4.dp)).background(back).padding(vertical = 8.dp), horizontalAlignment = Alignment.CenterHorizontally) {
            val ink = if (on && sure) c.app else c.muted
            if (!low) Text(if (on && !now!!.draw) "▲" else " ", color = ink)  // breath goes in at the top, out at the bottom
            Text("$hole", color = ink, fontWeight = FontWeight.Bold)
            if (!low) Text(if (on && now!!.draw) "▼" else " ", color = ink)
        }
    }
}

@Composable
private fun ChordNow(live: Live, big: Dp) = Column(Modifier.fillMaxWidth(), horizontalAlignment = Alignment.CenterHorizontally) {
    val chord = live.chord
    if (chord == null) Box(Modifier.height(big).fillMaxWidth(), Alignment.Center) { Muted(live.kind.hint) }
    else {
        Huge(AnnotatedString(chord.symbol), big, LocalColours.current.text)
        Muted("${chord.sure} % sure" + if (chord.other.isNotEmpty()) ", or ${chord.other}" else "")
    }
}

@Composable
private fun Keys(live: Live, big: Dp) = Column(Modifier.fillMaxWidth(), horizontalAlignment = Alignment.CenterHorizontally) {
    val c = LocalColours.current
    val held = live.keys
    val name = chordName(held)
    if (held.isEmpty()) Box(Modifier.height(big).fillMaxWidth(), Alignment.Center) {
        Muted(if (live.keyboards.isEmpty()) "Connect a MIDI keyboard by USB" else live.kind.hint)
    } else Huge(if (name != null) AnnotatedString(name) else if (held.size == 1) noteText(held[0]) else AnnotatedString(held.joinToString(" ") { letter(it) }),
        if (name == null && held.size > 2) big * 0.5f else big, c.text)
    Muted(held.joinToString("  ") { noteName(it) })
    var from by remember { mutableIntStateOf(48) }  // three octaves, moved to where the hands are
    if (held.isNotEmpty() && (held.min() < from || held.max() >= from + 36)) from = (held.min() / 12 * 12).coerceIn(0, 84)
    Canvas(Modifier.fillMaxWidth().padding(top = 16.dp).height(110.dp).semantics { contentDescription = "Keys held: " + held.joinToString { noteName(it) } }) {
        val w = size.width / 21
        fun white(m: Int) = intArrayOf(0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6)[m % 12] + 7 * ((m - from) / 12)
        val black = setOf(1, 3, 6, 8, 10)
        for (m in from until from + 36) if (m % 12 !in black) {
            drawRect(if (m in held) c.steady else c.text, Offset(white(m) * w + 1, 0f), Size(w - 2, size.height))
            if (m in held) drawCircle(c.app, w * 0.2f, Offset((white(m) + 0.5f) * w, size.height * 0.85f))
        }
        for (m in from until from + 36) if (m % 12 in black) {
            drawRect(c.app, Offset((white(m) + 0.7f) * w, 0f), Size(w * 0.6f, size.height * 0.62f))
            if (m in held) {
                drawRect(c.steady, Offset((white(m) + 0.7f) * w + 3, 0f), Size(w * 0.6f - 6, size.height * 0.62f - 3))
                drawCircle(c.app, w * 0.15f, Offset((white(m) + 1f) * w, size.height * 0.5f))
            }
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun InstrumentChoice(live: Live, done: () -> Unit) {
    androidx.activity.compose.BackHandler(onBack = done)
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(16.dp), Arrangement.spacedBy(8.dp)) {
        Text("What do you play?", style = MaterialTheme.typography.titleLarge)
        Column(Modifier.selectableGroup(), Arrangement.spacedBy(8.dp)) {
            for (k in Kind.entries) Choice(k.label, k == live.kind, Modifier.fillMaxWidth()) { live.kind = k; if (k != Kind.HARMONICA) done() }
        }
        if (live.kind == Kind.HARMONICA) {
            Text("The harmonica's key", Modifier.padding(top = 8.dp), style = MaterialTheme.typography.titleLarge)
            FlowRow(Modifier.selectableGroup(), Arrangement.spacedBy(8.dp), Arrangement.spacedBy(8.dp)) {
                for (k in HARP_KEYS) Choice(pretty(k), k == live.key, Modifier.widthIn(min = 64.dp)) { live.key = k }
            }
            Act("Done", Modifier.fillMaxWidth(), onClick = done)
        }
    }
}

// --- takes ---

internal fun minutes(s: Double) = "%d:%02d".format(s.toInt() / 60, s.toInt() % 60)

internal fun takeDate(app: android.content.Context, t: Take): String =
    DateUtils.formatDateTime(app, t.at, DateUtils.FORMAT_SHOW_DATE or DateUtils.FORMAT_SHOW_TIME or DateUtils.FORMAT_ABBREV_MONTH)

@Composable
fun TakesScreen(live: Live) {
    var open by remember { mutableStateOf<String?>(null) }
    val app = LocalContext.current
    fun name(t: Take) = takeDate(app, t)
    live.takes.all.find { it.id == open }?.let { return TakeScreen(live, it, name(it)) { open = null } }
    if (live.takes.all.isEmpty()) return Box(Modifier.fillMaxSize().padding(24.dp), Alignment.Center) { Muted("No takes yet. Press Record on the Play tab, or play along with a song.") }
    LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(16.dp, 8.dp)) {
        items(live.takes.all, { it.id }) { t ->
            ListRow(t.title.ifEmpty { name(t) }, listOfNotNull(if (t.title.isNotEmpty()) name(t) else t.kind?.label, if (t.seconds > 0) minutes(t.seconds.toDouble()) else null).joinToString(", "),
                t.score?.let { "$it" }, t.score?.let { "Score $it of 100" }) { open = t.id }
        }
    }
}

/** Something to open: its name, a line about it, and perhaps a number that counts. */
@Composable
internal fun ListRow(title: String, about: String, number: String? = null, numberSaid: String? = null, onClick: () -> Unit) {
    val c = LocalColours.current
    Row(Modifier.fillMaxWidth().heightIn(min = 72.dp).clickable(role = Role.Button, onClick = onClick).padding(vertical = 10.dp), Arrangement.spacedBy(12.dp), Alignment.CenterVertically) {
        Column(Modifier.weight(1f)) { Text(title, fontWeight = FontWeight.Bold); Muted(about) }
        if (number != null) Text(number, Modifier.semantics { contentDescription = numberSaid ?: number }, style = MaterialTheme.typography.titleLarge)
        Text("›", color = c.muted, style = MaterialTheme.typography.titleLarge)
    }
    HorizontalDivider(color = c.line)
}

/** At the end of a screen, and asked twice: it can't be undone. */
@Composable
internal fun DeleteAct(label: String, question: String, what: String, delete: () -> Unit) {
    var sure by remember { mutableStateOf(false) }
    TextButton({ sure = true }, Modifier.heightIn(min = 52.dp)) { Text(label, color = LocalColours.current.error) }
    if (sure) AlertDialog({ sure = false }, { TextButton({ sure = false; delete() }) { Text("Delete", color = LocalColours.current.error) } },
        dismissButton = { TextButton({ sure = false }) { Text("Keep") } }, title = { Text(question) }, text = { Text(what) })
}

@Composable
private fun TakeScreen(live: Live, t: Take, name: String, back: () -> Unit) {
    androidx.activity.compose.BackHandler(onBack = back)
    val c = LocalColours.current
    val playing = live.doing == "hear ${t.id}"
    val report = remember(t) { live.takes.report(t) }
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(16.dp, 10.dp), Arrangement.spacedBy(12.dp)) {
        BackTitle(t.title.ifEmpty { name }, back)
        Muted(listOfNotNull(if (t.title.isNotEmpty()) name else null, t.how.ifEmpty { t.kind?.label }, if (t.notes > 0) "${t.notes} ${if (t.kind == Kind.CHORDS) "chords" else "notes"} heard" else null).joinToString(", "))
        if (t.seconds > 0) LinearProgressIndicator({ if (playing) (live.elapsed / t.seconds).toFloat().coerceIn(0f, 1f) else 0f }, Modifier.fillMaxWidth().height(6.dp), color = c.text, trackColor = c.raised, drawStopIndicator = {})
        if (!t.sound.exists()) Muted("Played on another device. Only its notes and score are shared, not its sound.")
        else Act(if (playing) "■ Stop ${minutes(live.elapsed)}" else "▶ Hear it, ${minutes(t.seconds.toDouble())}", Modifier.fillMaxWidth(), live.running, c.play) { if (playing) live.stop() else live.hear(t) }
        if (report != null) ReportView(report)
        if (!playing) DeleteAct("Delete this take", "Delete this take?", "Its sound and notes are removed from this phone for good." + if (live.server != null && t.song.isNotEmpty()) " Its score stays on the server." else "") { live.delete(t); back() }
    }
}

@Composable
internal fun BackTitle(title: String, back: () -> Unit) = Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(12.dp), Alignment.CenterVertically) {
    Act("‹", Modifier.semantics { contentDescription = "Back" }, onClick = back)
    Text(title, Modifier.weight(1f), style = MaterialTheme.typography.titleLarge, maxLines = 2)
}

// --- tools ---

@Composable
fun ToolsScreen(live: Live) {
    var metronome by rememberSaveable { mutableStateOf(false) }
    Column {
        Row(Modifier.fillMaxWidth().padding(16.dp, 12.dp, 16.dp, 0.dp).selectableGroup(), Arrangement.spacedBy(8.dp)) {
            Choice("Tuner", !metronome, Modifier.weight(1f)) { metronome = false }
            Choice("Metronome", metronome, Modifier.weight(1f)) { metronome = true }
        }
        if (metronome) MetronomeScreen(live) else TunerScreen(live)
    }
}

// --- tuner ---

@Composable
fun TunerScreen(live: Live) {
    val c = LocalColours.current
    var guitar by rememberSaveable { mutableStateOf(live.kind == Kind.GUITAR) }
    var string by rememberSaveable { mutableStateOf<Int?>(null) }  // null: the nearest
    LaunchedEffect(guitar) {
        live.listen(when { guitar -> Kind.GUITAR; live.kind in setOf(Kind.KEYBOARD, Kind.CHORDS, Kind.HARMONICA, Kind.GUITAR) -> Kind.MELODIC; else -> live.kind })
    }
    val midi = live.steadyMidi
    val want = midi?.let { if (!guitar) it.roundToInt() else string ?: nearestString(it) }
    BoxWithConstraints(Modifier.fillMaxSize()) {
        val big = minOf(maxWidth * 0.4f, maxHeight * 0.3f)
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(16.dp, 12.dp), Arrangement.spacedBy(12.dp), Alignment.CenterHorizontally) {
            if (want == null) Box(Modifier.height(big), Alignment.Center) { Muted(if (guitar) "Play one string" else "Play or sing a note") }
            else Huge(noteText(want), big, if (live.sounding) c.text else c.muted)
            val cents = if (midi == null || want == null) null else (midi - want) * 100
            CentsMeter(cents, live.sounding)
            Text(if (cents == null) " " else if (guitar) tuneString(midi!!, want!!) else offBy(cents),
                color = if (live.sounding) c.text else c.muted, style = MaterialTheme.typography.titleLarge)
            Row(Modifier.fillMaxWidth().selectableGroup(), Arrangement.spacedBy(8.dp)) {
                Choice("Any note", !guitar, Modifier.weight(1f)) { guitar = false }
                Choice("Guitar strings", guitar, Modifier.weight(1f)) { guitar = true }
            }
            if (guitar) {
                Row(Modifier.fillMaxWidth().selectableGroup(), Arrangement.spacedBy(6.dp)) {
                    for (m in GUITAR) Choice(noteName(m), string == m, Modifier.weight(1f)) { string = if (string == m) null else m }
                }
                Muted(if (string == null) "It finds the nearest string. Tap one to tune only that." else "Tap the string again to go back to the nearest one.")
            }
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                Act("−", Modifier.semantics { contentDescription = "Lower the reference pitch" }) { live.a4-- }
                Text("A4 is ${live.a4} Hz")
                Act("+", Modifier.semantics { contentDescription = "Raise the reference pitch" }) { live.a4++ }
            }
        }
    }
}

// --- metronome ---

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun MetronomeScreen(live: Live) {
    val c = LocalColours.current
    val on = live.beat >= 0
    val taps = remember { mutableListOf<Long>() }
    var started by remember { mutableStateOf(live.bpm to live.beats) }
    // A new tempo while it runs: start again, once the choice has come to rest.
    LaunchedEffect(live.bpm, live.beats) { if (on && started != live.bpm to live.beats) { delay(300); started = live.bpm to live.beats; live.startMetronome() } }
    BoxWithConstraints(Modifier.fillMaxSize()) {
        val big = minOf(maxWidth * 0.4f, maxHeight * 0.28f)
        Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(16.dp, 12.dp), Arrangement.spacedBy(14.dp), Alignment.CenterHorizontally) {
            Huge(AnnotatedString("${live.bpm}"), big, c.text)
            Muted("beats per minute")
            Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(6.dp)) {
                for (i in 0 until live.beats) {
                    val now = on && live.beat % live.beats == i
                    Box(Modifier.weight(1f).height(56.dp).clip(RoundedCornerShape(6.dp)).background(if (now) c.steady else c.raised), Alignment.Center) {
                        Text("${i + 1}", color = if (now) c.app else c.muted, fontWeight = if (now || i == 0) FontWeight.Bold else null)
                    }
                }
            }
            Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(8.dp), Alignment.CenterVertically) {
                Act("−", Modifier.semantics { contentDescription = "Slower by one" }) { live.bpm = (live.bpm - 1).coerceAtLeast(30) }
                Slider(live.bpm.toFloat(), { live.bpm = it.roundToInt() }, Modifier.weight(1f).semantics { contentDescription = "Tempo" }, valueRange = 30f..300f)
                Act("+", Modifier.semantics { contentDescription = "Faster by one" }) { live.bpm = (live.bpm + 1).coerceAtMost(300) }
            }
            Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(8.dp)) {
                Act("Tap the beat", Modifier.weight(1f).height(60.dp)) {
                    val now = android.os.SystemClock.uptimeMillis()
                    if (taps.isNotEmpty() && now - taps.last() > 2500) taps.clear()
                    taps += now
                    tapTempo(taps)?.let { live.bpm = it }
                }
                Act(if (on) "■ Stop" else "▶ Start", Modifier.weight(1f), live.running, c.play) {
                    if (on) live.stop() else { started = live.bpm to live.beats; live.startMetronome() }
                }
            }
            Muted("Beats in a bar")
            Row(Modifier.fillMaxWidth().selectableGroup(), Arrangement.spacedBy(6.dp)) {
                for (n in 2..7) Choice("$n", n == live.beats, Modifier.weight(1f)) { live.beats = n }
            }
            if (live.bluetooth) Muted("Bluetooth headphones play the click late. Wired ones or the speaker keep it together with the screen.")
        }
    }
}

// --- setup ---

@Composable
fun SetupScreen(live: Live) {
    val c = LocalColours.current
    var licences by rememberSaveable { mutableStateOf(false) }
    if (licences) return Licences { licences = false }
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(16.dp), Arrangement.spacedBy(10.dp)) {
        Text("Microphone", style = MaterialTheme.typography.titleLarge)
        Muted(live.micName)
        Canvas(Modifier.fillMaxWidth().height(20.dp).semantics { contentDescription = "Level of the microphone" }) {
            fun x(db: Double) = (size.width * ((db + 90) / 90).coerceIn(0.0, 1.0)).toFloat()
            drawRect(c.raised)
            drawRect(c.steady, size = Size(x(live.levelDb), size.height))
            drawLine(c.text, Offset(x(GATE), 0f), Offset(x(GATE), size.height), 2.dp.toPx())
        }
        val quiet = live.quietDb
        Text(when {
            quiet == null -> "Keep quiet for three seconds to check the room."
            live.humHz > 0 && quiet > GATE - 15 -> "There is a ${live.humHz} Hz hum from the mains. Unplug the charger, or move away from lamps and amplifiers."
            quiet < GATE - 10 -> "The room is quiet enough. Notes count from the line on."
            quiet < GATE -> "The room is a little noisy. Soft notes may be missed."
            else -> "The room is too noisy: it is louder than soft notes. Move away from fans and traffic, or closer to your instrument."
        })

        Text("Delay", Modifier.padding(top = 16.dp), style = MaterialTheme.typography.titleLarge)
        Muted("Sound: ${live.outputName}")
        val d = live.delay
        Text(when (d?.state) {
            "running" -> "Measuring. Keep quiet for a few seconds."
            "done" -> "%.0f milliseconds from the sound to the microphone. Your timing is judged with this taken off.".format(d.ms)
            "failed" -> "The beeps were not heard. Turn the volume up, or hold one side of the headphones against the phone's microphone."
            else -> "Not measured yet. Without it, playing along looks late. It plays five short beeps."
        })
        if (live.bluetooth) Text("Bluetooth adds a long delay that can change every time it connects. Measure again each time, or use wired headphones.", color = c.error)
        var mute by remember { mutableStateOf(false) }
        Act(if (d?.state == "done") "Measure again" else "Measure the delay", Modifier.fillMaxWidth(), live.running && d?.state != "running") {
            mute = live.muted
            if (!mute) live.measureDelay()
        }
        if (mute) Text("The phone's media volume is off. Turn it up to about half first.", color = c.error)

        Text("MIDI keyboards", Modifier.padding(top = 16.dp), style = MaterialTheme.typography.titleLarge)
        Muted(if (live.keyboards.isEmpty()) "None connected. Plug one in by USB." else live.keyboards.joinToString {
            it.properties.getString(android.media.midi.MidiDeviceInfo.PROPERTY_NAME) ?: "Keyboard" })

        Row(Modifier.fillMaxWidth().padding(top = 16.dp).heightIn(min = 56.dp).toggleable(live.highContrast, role = Role.Switch) { live.highContrast = it },
            Arrangement.SpaceBetween, Alignment.CenterVertically) {
            Text("High contrast", style = MaterialTheme.typography.titleLarge)
            Switch(live.highContrast, null)
        }
        ServerSetup(live)
        Muted(if (live.server == null) "Nothing F0Craft hears leaves this phone." else "The sound of your takes stays on this phone. Songs, recordings you add to be analysed, and the notes and scores of your takes of songs go to your server, and nowhere else.")
        TextButton({ licences = true }) { Text("Licences") }
    }
}

@Composable
private fun ServerSetup(live: Live) = Column(Modifier.fillMaxWidth().padding(top = 16.dp), Arrangement.spacedBy(10.dp)) {
    val c = LocalColours.current
    Text("Your server", style = MaterialTheme.typography.titleLarge)
    val s = live.server
    if (s != null) {
        Text("Connected to ${s.host}")
        Muted(when {
            live.syncing -> "Comparing songs and takes."
            live.away != null -> "${live.away} Everything on this phone works as always, and is sent when the server can be used."
            live.recordingsWait -> "Songs and takes are up to date. Recordings are fetched on Wi-Fi."
            else -> "Songs and takes are up to date."
        })
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Act("Compare now", Modifier.weight(1f), !live.syncing) { live.syncNow() }
            Act("Disconnect", Modifier.weight(1f)) { live.disconnect() }
        }
        return@Column
    }
    Muted("Optional. With F0Craft's server on a computer of yours, songs and takes are shared with it, and it finds the notes and chords in recordings.")
    var address by rememberSaveable { mutableStateOf("") }
    var code by rememberSaveable { mutableStateOf("") }
    OutlinedTextField(address, { address = it }, Modifier.fillMaxWidth(), label = { Text("Address, such as 192.168.1.20") }, singleLine = true,
        keyboardOptions = KeyboardOptions(autoCorrectEnabled = false, keyboardType = KeyboardType.Uri))
    OutlinedTextField(code, { code = it }, Modifier.fillMaxWidth(), label = { Text("Code, from ./f0craft code on it") }, maxLines = 2,
        keyboardOptions = KeyboardOptions(autoCorrectEnabled = false, keyboardType = KeyboardType.Password))
    live.away?.let { Text(it, color = c.error) }
    Act(if (live.connecting) "Connecting" else "Connect", Modifier.fillMaxWidth(), !live.connecting && address.isNotBlank() && code.isNotBlank()) { live.connect(address, code) }
}

/** Once, the first time: what is optional can be had later. */
@Composable
fun Welcome(live: Live) = Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(24.dp), Arrangement.spacedBy(16.dp, Alignment.CenterVertically)) {
    Text("How will you use F0Craft?", style = MaterialTheme.typography.titleLarge)
    Act("Just play", Modifier.fillMaxWidth().height(60.dp), fill = LocalColours.current.play) { live.welcome() }
    Muted("Tuner, metronome, takes, and playing along with MIDI files and scores. Nothing else is needed.")
    Act("Use my server too", Modifier.fillMaxWidth().height(60.dp)) { live.welcome(); live.tab = Tab.SETUP }
    Muted("Shares songs and takes with your computer, and analyses recordings. It needs F0Craft's server on a computer of yours. You can do this later in Setup.")
}

private const val GATE = -45.0  // PitchConfig::gate_dbfs

@Composable
private fun Licences(done: () -> Unit) {
    androidx.activity.compose.BackHandler(onBack = done)
    val app = LocalContext.current
    val font = remember { app.assets.open("atkinson-hyperlegible-license.txt").bufferedReader().readText() }
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(16.dp), Arrangement.spacedBy(12.dp)) {
        Act("Back", onClick = done)
        Text("F0Craft is free software under the GNU Affero General Public License, version 3 or later, without any warranty. Its source is at github.com/d093w1z/f0craft.")
        Text("aubio, which hears the pitch, is free software under the GNU General Public License, version 3 or later. nlohmann/json is under the MIT licence.")
        Text("The typeface is Atkinson Hyperlegible:")
        Muted(font)
    }
}
