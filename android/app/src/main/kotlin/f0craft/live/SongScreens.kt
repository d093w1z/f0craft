package f0craft.live

import android.net.Uri
import android.provider.OpenableColumns
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts.OpenDocument
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.clipRect
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.drawText
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.roundToInt

@Composable
fun SongsScreen(live: Live) {
    var open by remember { mutableStateOf<Song?>(null) }
    var delete by remember { mutableStateOf<SongItem?>(null) }
    open?.let { song -> return SongScreen(live, song) { live.report = null; if (live.doing == Live.SONG) live.stop(); open = null } }
    val app = LocalContext.current
    val pick = rememberLauncherForActivityResult(OpenDocument()) { uri: Uri? ->
        if (uri != null) live.import {
            val name = app.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { if (it.moveToFirst()) it.getString(0) else null } ?: "Song"
            app.contentResolver.openInputStream(uri)!!.use { it.readSong() to name }
        }
    }
    Column(Modifier.fillMaxSize()) {
        Row(Modifier.fillMaxWidth().padding(16.dp, 12.dp), Arrangement.spacedBy(12.dp), Alignment.CenterVertically) {
            Muted(if (live.importing) "Adding the song." else "MIDI files and MusicXML scores.", Modifier.weight(1f))
            Act("Add a song", enabled = !live.importing) { pick.launch(arrayOf("*/*")) }  // few phones know the types of scores
        }
        if (live.songs.all.isEmpty()) Box(Modifier.fillMaxSize().padding(24.dp), Alignment.Center) { Muted("No songs yet. Add a MIDI file or a MusicXML score from this phone.") }
        LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(16.dp, 0.dp)) {
            items(live.songs.all, { it.id }) { s ->
                Row(Modifier.fillMaxWidth().heightIn(min = 64.dp).clickable { open = live.songs.open(s) }.padding(vertical = 8.dp), Arrangement.spacedBy(8.dp), Alignment.CenterVertically) {
                    Column(Modifier.weight(1f)) {
                        Text(s.title, fontWeight = FontWeight.Bold)
                        Muted(listOf(s.artist, minutes(s.seconds.toDouble())).filter { it.isNotEmpty() }.joinToString(", "))
                    }
                    Act("Delete") { delete = s }
                }
                HorizontalDivider(color = LocalColours.current.line)
            }
        }
    }
    delete?.let { s ->
        AlertDialog({ delete = null }, { TextButton({ live.songs.delete(s); delete = null }) { Text("Delete") } },
            dismissButton = { TextButton({ delete = null }) { Text("Keep") } },
            title = { Text("Delete ${s.title}?") }, text = { Text("The song is removed from this phone. Your takes of it stay.") })
    }
}

@OptIn(ExperimentalLayoutApi::class, ExperimentalMaterial3Api::class)
@Composable
private fun SongScreen(live: Live, song: Song, back: () -> Unit) {
    BackHandler(onBack = back)
    LaunchedEffect(Unit) { live.listen(live.kind) }
    val c = LocalColours.current
    var part by remember { mutableStateOf(song.parts.first()) }
    var speed by remember { mutableFloatStateOf(1f) }
    var from by remember { mutableIntStateOf(1) }       // bars, both played
    var to by remember { mutableIntStateOf(song.bars.size) }
    var loop by remember { mutableStateOf(false) }
    var click by remember { mutableStateOf(false) }
    var mine by remember { mutableFloatStateOf(if (song.parts.size > 1) 0.4f else 0.8f) }
    var others by remember { mutableFloatStateOf(0.8f) }
    val on = live.doing == Live.SONG
    val start = if (from == 1) 0.0 else song.bars[from - 1].start
    val end = if (to == song.bars.size) song.end else song.endOf(to)
    Column(Modifier.fillMaxSize().padding(horizontal = 16.dp), Arrangement.spacedBy(10.dp)) {
        Row(Modifier.fillMaxWidth().padding(top = 10.dp), Arrangement.spacedBy(12.dp), Alignment.CenterVertically) {
            Text(song.item.title, Modifier.weight(1f), style = MaterialTheme.typography.titleLarge, maxLines = 2)
            Act("Back", onClick = back)
            Act(if (on) "■ Stop" else "▶ Start", enabled = live.running) {
                if (on) live.stop() else { live.mix(others, mine); live.play(song, part, start, end, loop, speed.toDouble(), click) }
            }
        }
        Lane(live, song, part, start, Modifier.fillMaxWidth().weight(1f))
        if (on) return@Column  // while playing, the notes have the screen
        Column(Modifier.weight(1.4f).verticalScroll(rememberScrollState()), Arrangement.spacedBy(10.dp)) {
            live.report?.let { ReportView(it) }
            if (live.delay?.state != "done") Text("Measure the delay first, in Setup. Without it your timing looks late.", color = c.error)
            if (live.speaker && live.kind != Kind.KEYBOARD) Muted("Use headphones, or the microphone hears the song as well as you.")
            if (live.bluetooth) Muted("Bluetooth headphones are late, and not always equally. Wired ones are better for this.")
            if (live.kind == Kind.CHORDS && song.chords.isEmpty()) Muted("This song has no chords written, so a take can't be scored.")
            if (song.parts.size > 1) {
                Muted("Your part, played on: ${live.kind.label}")
                FlowRow(Modifier.selectableGroup(), Arrangement.spacedBy(8.dp), Arrangement.spacedBy(8.dp)) { for (p in song.parts) Choice(p.name, p === part) { part = p } }
            }
            Muted(if (speed == 1f) "Speed: as written" else "Speed: ${(speed * 100).roundToInt()} %")
            Slider(speed, { speed = (it * 20).roundToInt() / 20f }, Modifier.semantics { contentDescription = "Speed" }, valueRange = 0.5f..1.25f)
            if (song.bars.size > 1) {
                Muted(if (from == 1 && to == song.bars.size) "Bars: all ${song.bars.size}" else "Bars $from to $to of ${song.bars.size}")
                RangeSlider(from.toFloat()..to.toFloat(), { from = it.start.roundToInt(); to = max(from, it.endInclusive.roundToInt()) },
                    Modifier.semantics { contentDescription = "Bars to play" }, valueRange = 1f..song.bars.size.toFloat())
            }
            Toggle("Repeat", loop) { loop = it }
            if (song.steady) Toggle("Click along", click) { click = it }
            Muted("Your part's volume")
            Slider(mine, { mine = it; live.mix(others, mine) }, Modifier.semantics { contentDescription = "Your part's volume" })
            if (song.parts.size > 1) {
                Muted("The other parts' volume")
                Slider(others, { others = it; live.mix(others, mine) }, Modifier.semantics { contentDescription = "The other parts' volume" })
            }
        }
    }
}

@Composable
private fun Toggle(label: String, on: Boolean, change: (Boolean) -> Unit) =
    Row(Modifier.fillMaxWidth().heightIn(min = 48.dp).toggleable(on, role = Role.Switch, onValueChange = change), Arrangement.SpaceBetween, Alignment.CenterVertically) {
        Text(label); Switch(on, null)
    }

/** The part to play, moving towards the line where it is now, and over it what was heard. */
@Composable
private fun Lane(live: Live, song: Song, part: SongPart, start: Double, modifier: Modifier) {
    val c = LocalColours.current
    val measure = rememberTextMeasurer(64)
    val small = TextStyle(fontFamily = FONT, fontSize = 13.sp)
    val lo = remember(part) { part.notes.minOf { it.pitch } - 3 }
    val hi = remember(part) { max(part.notes.maxOf { it.pitch } + 3, lo + 14) }
    val marks = live.report?.notes?.toMap()
    val heard = live.heard
    Canvas(modifier.background(c.panel).semantics { contentDescription = "The notes of ${part.name}" }) {
        live.clock  // read here: a new moment draws again
        val now = live.songTime ?: start
        val top = if (song.chords.isEmpty()) 0f else 30.dp.toPx()
        val perSec = size.width / 6f
        val line = size.width * 0.3f
        fun x(t: Double) = line + ((t - now) * perSec).toFloat()
        val row = (size.height - top) / (hi - lo)
        fun y(m: Double) = top + ((hi - m) * row).toFloat()
        clipRect {
            for (b in song.bars) if (x(b.start) in -60f..size.width) {
                drawLine(c.line, Offset(x(b.start), 0f), Offset(x(b.start), size.height), 1.dp.toPx())
                drawText(measure, "${b.number}", Offset(x(b.start) + 4, size.height - 20.dp.toPx()), small.copy(color = c.muted))
            }
            for (h in song.chords) if (x(h.end) > 0 && x(h.start) < size.width) {
                val sounding = now >= h.start && now < h.end
                drawText(measure, h.symbol, Offset(max(x(h.start) + 4, 4f), 4f), small.copy(fontSize = 17.sp, fontWeight = FontWeight.Bold, color = if (sounding) c.text else c.muted))
            }
            for (n in part.notes) if (x(n.start + n.dur) > 0 && x(n.start) < size.width) {
                val mark = marks?.get(n.id)
                val h = max(row * 0.8f, 8.dp.toPx())
                val at = Offset(x(n.start), y(n.pitch.toDouble()) - h / 2)
                val box = Size(max((n.dur * perSec).toFloat() - 3, 4f), h)
                if (mark == Mark.MISSED) drawRect(c.muted, at, box, style = Stroke(2.dp.toPx())) else drawRect(mark?.let { colour(it, c) } ?: c.control, at, box)
                if (box.width > 30.dp.toPx()) drawText(measure, label(n.pitch, live), Offset(at.x + 4, at.y + h / 2 - 9.dp.toPx()), small.copy(color = if (mark == Mark.MISSED) c.text else c.app, fontWeight = FontWeight.Bold))
            }
            // What was heard, at the time it was played: in line with the notes when it is right.
            var last: Heard? = null
            for (h in live.trail) {
                val a = last
                last = if (h != null && h.settled && h.songTime != null) h else null
                val b = last ?: continue
                if (a == null || b.songTime!! <= a.songTime!! || b.songTime - a.songTime > 0.2) continue
                drawLine(c.text, Offset(x(a.songTime), y(a.midi)), Offset(x(b.songTime), y(b.midi)), 4.dp.toPx(), StrokeCap.Round)
            }
            drawLine(c.text, Offset(line, 0f), Offset(line, size.height), 2.dp.toPx())
            if (live.countingIn) drawText(measure, "Get ready", Offset(line + 12.dp.toPx(), size.height / 2), small.copy(fontSize = 22.sp, color = c.text))
            if (heard != null && live.sounding && heard.settled)
                drawText(measure, noteName(heard.midi.roundToInt()) + if (abs(heard.cents) > 25) (if (heard.cents > 0) " sharp" else " flat") else "",
                    Offset(6f, size.height - 48.dp.toPx()), small.copy(fontSize = 20.sp, fontWeight = FontWeight.Bold, color = c.text))
        }
    }
}

private fun label(pitch: Int, live: Live) = when (live.kind) {
    Kind.HARMONICA -> harpSpot(pitch, live.key)?.let { harpTab(it.hole, it.draw, it.bend) } ?: noteName(pitch)
    Kind.GUITAR -> GUITAR.withIndex().filter { pitch - it.value in 0..19 }.minByOrNull { pitch - it.value }?.let { "${6 - it.index}:${pitch - it.value}" } ?: noteName(pitch)
    else -> noteName(pitch)
}

private fun colour(m: Mark, c: Colours) = when (m) { Mark.HIT -> c.steady; Mark.EARLY -> c.vibrato; Mark.LATE -> c.bend; Mark.MISSED -> c.muted }

// --- how it went ---

/** On time in the middle, early above, late below, missed hollow: told by place and shape as well as colour. */
private fun DrawScope.mark(m: Mark, c: Colours, at: Offset, s: Size) {
    val h = s.height * 0.5f
    when (m) {
        Mark.HIT -> drawRect(c.steady, Offset(at.x, at.y + h / 2), Size(s.width, h))
        Mark.EARLY -> drawRect(c.vibrato, at, Size(s.width, h))
        Mark.LATE -> drawRect(c.bend, Offset(at.x, at.y + h), Size(s.width, h))
        Mark.MISSED -> drawRect(c.muted, Offset(at.x + 1, at.y + h / 2), Size(s.width - 2, h), style = Stroke(2f))
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun ReportView(r: Report) = Column(Modifier.fillMaxWidth(), Arrangement.spacedBy(8.dp)) {
    val c = LocalColours.current
    val what = if (r.chords) "chords" else "notes"
    Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(16.dp), Alignment.CenterVertically) {
        Text("${r.score}", Modifier.semantics { contentDescription = "Score ${r.score} of 100" }, fontSize = 56.sp, lineHeight = 56.sp, fontWeight = FontWeight.Bold)
        Column {
            Text("${r.matched} of ${r.expected} $what right")
            Muted("${r.missed} missed, ${r.extra} extra")
            r.lateMs?.let { Muted(when { abs(it) < (if (r.chords) 50 else 15) -> "On the beat"; it > 0 -> "Late by ${it.roundToInt()} ms on average"; else -> "Early by ${-it.roundToInt()} ms on average" }) }
            r.cents?.let { Muted("Pitch within ${it.roundToInt()} cents on average") }
        }
    }
    val perRow = 32
    val rows = (r.notes.size + perRow - 1) / perRow
    Canvas(Modifier.fillMaxWidth().height((rows * 26).dp).semantics { contentDescription = "Each of the $what in order" }) {
        val w = size.width / perRow
        r.notes.forEachIndexed { i, (_, m) -> mark(m, c, Offset(i % perRow * w + 1, i / perRow * 26.dp.toPx()), Size(w - 3, 20.dp.toPx())) }
    }
    FlowRow(horizontalArrangement = Arrangement.spacedBy(14.dp)) {
        for ((m, name) in listOf(Mark.HIT to "on time", Mark.EARLY to "early", Mark.LATE to "late", Mark.MISSED to "missed")) Row(verticalAlignment = Alignment.CenterVertically) {
            Canvas(Modifier.size(10.dp, 18.dp)) { mark(m, c, Offset.Zero, size) }
            Muted(" $name")
        }
    }
}
