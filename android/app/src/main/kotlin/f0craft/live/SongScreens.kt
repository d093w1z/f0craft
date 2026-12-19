package f0craft.live

import android.net.Uri
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts.OpenDocument
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.ScrollState
import androidx.compose.foundation.background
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
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.drawText
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.roundToInt

/** A song being practised and how: kept while other tabs are looked at. */
class Practice(val song: Song, kind: Kind, val drill: Drill? = null, val parent: Practice? = null) {
    var part by mutableStateOf(song.parts.first())
    var steps by mutableIntStateOf(0)         // half steps the whole song is moved by
    var octave by mutableStateOf<Int?>(null)  // octaves the player's part is moved by; null: as suits the instrument
    val chords by derivedStateOf { song.chords.map { SongChord(pretty(movedChord(it.symbol, steps)), it.start, it.end) } }
    var speed by mutableFloatStateOf(1f)
    var from by mutableIntStateOf(1)  // bars, both played
    var to by mutableIntStateOf(song.bars.size)
    var loop by mutableStateOf(false)
    var click by mutableStateOf(false)
    var mine by mutableFloatStateOf(if (song.recording != null) 0f else if (song.parts.size > 1 || kind == Kind.CHORDS) 0.4f else 0.8f)
    var others by mutableFloatStateOf(0.8f)
    /** The recording itself, as it was played; in another key or at another speed the phone plays the parts it knows. */
    val recorded get() = song.recording != null && steps == 0 && speed == 1f
    val scroll = ScrollState(0)  // back from an exercise, the song is where it was left
    val start get() = if (from == 1) 0.0 else song.bars[from - 1].start
    val end get() = if (to == song.bars.size) song.end else song.endOf(to)
}

@Composable
fun SongsScreen(live: Live) {
    live.practice?.let { p -> return SongScreen(live, p) { live.report = null; if (live.doing == Live.SONG) live.stop(); live.practice = p.parent } }
    val pick = rememberLauncherForActivityResult(OpenDocument()) { uri: Uri? ->
        if (uri != null) live.import(uri)
    }
    Column(Modifier.fillMaxSize().padding(horizontal = 16.dp)) {
        LazyColumn(Modifier.weight(1f), contentPadding = PaddingValues(vertical = 8.dp)) {
            items(live.songs.all, { it.id }) { s ->
                ListRow(s.title, listOf(s.artist, minutes(s.seconds.toDouble())).filter { it.isNotEmpty() }.joinToString(", ")) {
                    val song = live.songs.open(s)
                    if (song.parts.isEmpty()) live.tell("No notes or chords were found in ${s.title}, so there is nothing to play along to.") else live.practice = Practice(song, live.kind)
                }
            }
            items(live.elsewhere, { "there " + it.id }) { e -> ListRow(e.title, "On the server only. Tap to get it.") { live.fetch(e) } }
            item {
                val what = if (live.server != null) "recordings, MIDI files and MusicXML scores" else "MIDI files and MusicXML scores"
                Column(Modifier.padding(vertical = 16.dp), Arrangement.spacedBy(8.dp)) {
                    for (j in live.coming) Text(if (j.percent == null) "${j.title}: waits for the server" else "${j.title}: being analysed, ${j.percent} %")
                    if (live.server != null) live.away?.let { Muted("$it Songs and takes on this phone work as always.") }
                    Muted(if (live.songs.all.isEmpty()) "No songs yet. You can add $what." else "Open a song to play along. You can add $what.")
                }
            }
        }
        Act(if (live.importing) "Adding the song" else "Add a song", Modifier.fillMaxWidth().padding(bottom = 10.dp), !live.importing) { pick.launch(arrayOf("*/*")) }  // few phones know the types of scores
    }
}

@Composable
internal fun SongScreen(live: Live, p: Practice, back: () -> Unit) {
    LaunchedEffect(Unit) { live.listen(live.kind) }
    val c = LocalColours.current
    val on = live.doing == Live.SONG
    BackHandler { if (on) live.stop() else back() }
    if (!on) return SongSettings(live, p, back)
    val now = live.songTime ?: p.start
    BoxWithConstraints(Modifier.fillMaxSize().padding(16.dp, 10.dp)) {
        val stop = @Composable { m: Modifier -> Act("■ Stop", m) { live.stop() } }
        val where = @Composable {
            val bar = p.song.bars.indexOfLast { it.start <= now + 0.01 }.coerceAtLeast(0) + 1
            Muted("${p.song.item.title}, bar $bar of ${p.song.bars.size}")
            LinearProgressIndicator({ ((now - p.start) / (p.end - p.start)).toFloat().coerceIn(0f, 1f) }, Modifier.fillMaxWidth().height(6.dp), color = c.text, trackColor = c.raised, drawStopIndicator = {})
        }
        if (maxWidth > maxHeight) Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            Column(Modifier.weight(0.42f).fillMaxHeight(), Arrangement.spacedBy(8.dp)) { where(); Box(Modifier.weight(1f)) { NowNext(live, p, now, true) }; stop(Modifier.fillMaxWidth()) }
            Lane(live, p, Modifier.weight(1f).fillMaxHeight())
        } else Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
            where(); NowNext(live, p, now, false); Lane(live, p, Modifier.fillMaxWidth().weight(1f)); stop(Modifier.fillMaxWidth().height(60.dp))
        }
    }
}

/** What is due at [t] and what follows, written for the instrument: the big word, and how to play it. */
private class Due(val id: String, val word: String, val how: String, val start: Double, val end: Double)
private fun due(live: Live, p: Practice): List<Due> =
    if (live.kind == Kind.CHORDS && p.chords.isNotEmpty()) p.chords.mapIndexed { i, h -> Due("chord $i", h.symbol, "", h.start, h.end) }
    else live.mine!!.notes.map { Due(it.id, label(it.pitch, live), how(it.pitch, live), it.start, it.start + it.dur) }

@Composable
private fun NowNext(live: Live, p: Practice, t: Double, narrow: Boolean) {
    val c = LocalColours.current
    val all = remember(live.mine, p.chords, live.kind, live.key) { due(live, p) }
    val i = all.indexOfLast { it.start <= t && t < it.end }.let { if (it >= 0) it else all.indexOfFirst { n -> n.start > t } }
    val now = all.getOrNull(i)
    val next = all.getOrNull(i + 1)
    val waiting = now != null && now.start > t
    @Composable fun one(title: String, d: Due?, big: Boolean, m: Modifier) = Column(m.background(c.panel).padding(12.dp, 8.dp)) {
        Muted(title)
        val size = with(LocalDensity.current) { (if (big) 60.dp else 40.dp).toSp() }  // as large on every phone: read from a music stand
        Text(d?.word ?: " ", color = if (big) c.text else c.muted, maxLines = 1, softWrap = false, fontSize = size, lineHeight = size, fontWeight = FontWeight.Bold)
        if (d == null || d.how.isNotEmpty()) Muted(d?.how ?: " ")
    }
    val first = @Composable { m: Modifier -> one(if (live.countingIn) "Starts in ${live.countIn}" else if (waiting) "Coming" else "Now", now, true, m) }
    if (narrow) Column(verticalArrangement = Arrangement.spacedBy(8.dp)) { first(Modifier.fillMaxWidth()); Muted("Next: ${next?.word ?: "the end"}") }
    else Row(Modifier.height(IntrinsicSize.Min), Arrangement.spacedBy(8.dp)) { first(Modifier.weight(1.3f).fillMaxHeight()); one("Next", next, false, Modifier.weight(1f).fillMaxHeight()) }
}

@OptIn(ExperimentalLayoutApi::class, ExperimentalMaterial3Api::class)
@Composable
private fun SongSettings(live: Live, p: Practice, back: () -> Unit) {
    val c = LocalColours.current
    val song = p.song
    var choosing by remember { mutableStateOf(false) }
    if (choosing) return InstrumentChoice(live) { choosing = false }
    Column(Modifier.fillMaxSize().padding(16.dp, 10.dp), Arrangement.spacedBy(10.dp)) {
        Column(Modifier.weight(1f).verticalScroll(p.scroll), Arrangement.spacedBy(10.dp)) {
            BackTitle(song.item.title, back)
            p.drill?.let { if (it.instructions.isNotEmpty()) Text(it.instructions); Muted(it.notation) }
            live.report?.let { ReportView(it) }
            Lane(live, p, Modifier.fillMaxWidth().height(230.dp))
            if (live.report == null) Muted("Press Start and listen to one bar of clicks. Play each note as it reaches the line: it turns gold when it is right.")
            if (live.delay?.state != "done") {
                Text(if (live.delay?.state == "running") "Measuring. Keep quiet for a few seconds." else "Your timing can't be judged yet: the phone doesn't know its own delay. Measuring it takes five short beeps.")
                if (live.delay?.state != "running") Act("Measure the delay", Modifier.fillMaxWidth(), live.running) { if (!live.muted) live.measureDelay() else live.tell("The phone's media volume is off. Turn it up to about half first.") }
            }
            if (live.silent) Muted("Without headphones the song is silent while you play, so that only you are scored. Wired headphones let you hear it.")
            if (live.bluetooth) Muted("Bluetooth headphones are late, and not always equally. Wired ones are better for this.")
            if (song.recording != null && !p.recorded) Muted("In another key or at another speed you hear the parts F0Craft found, not the recording.")
            if (song.chordsOnly && live.kind != Kind.CHORDS) Muted("Only the chords of this recording are known. Choose Chords to be scored.")
            if (live.kind == Kind.CHORDS && song.chords.isEmpty()) Muted("This song has no chords written, so a take can't be scored.")

            Heading("You play")
            Act(live.kind.label + if (live.kind == Kind.HARMONICA) " in ${pretty(live.key)}" else "", Modifier.fillMaxWidth()) { choosing = true }
            if (song.parts.size > 1) FlowRow(Modifier.selectableGroup(), Arrangement.spacedBy(8.dp), Arrangement.spacedBy(8.dp)) {
                for (x in song.parts) Choice(x.name, x === p.part) { p.part = x; p.octave = null; live.report = null }
            }
            if (live.kind != Kind.CHORDS) {
                val o = live.octave
                Stepper(if (o == 0) "Octave: as written" else "Octave: ${abs(o)} octave${if (abs(o) > 1) "s" else ""} ${if (o > 0) "higher" else "lower"}", "octave", o > -5, o < 5) { p.octave = o + it; live.report = null }
                if (p.octave == null && o != 0) Muted("Moved to where your instrument plays it best.")
                val pitches = live.mine!!.notes.map { it.pitch }
                val not = unplayable(pitches, live.kind, live.key)
                if (not > 0) Text("$not of its ${pitches.size} notes " + when (live.kind) {
                    Kind.HARMONICA -> "are not on a ${pretty(live.key)} harmonica." + bestHarp(pitches, live.key).let { if (it == live.key) "" else " ${if (it in listOf("A", "Ab", "E", "Eb", "F", "F#")) "An" else "A"} ${pretty(it)} harmonica suits it better." }
                    Kind.GUITAR -> "are not on a guitar in standard tuning."
                    else -> "are not on the keyboard."
                })
            }

            Heading("Practice")
            Stepper(if (p.steps == 0) "Key: as written" else "Key: ${abs(p.steps)} half step${if (abs(p.steps) > 1) "s" else ""} ${if (p.steps > 0) "higher" else "lower"}", "key", p.steps > -11, p.steps < 11) { p.steps += it; live.report = null }
            Text(if (p.speed == 1f) "Speed: as written" else "Speed: ${(p.speed * 100).roundToInt()} %")
            Slider(p.speed, { p.speed = (it * 20).roundToInt() / 20f }, Modifier.semantics { contentDescription = "Speed" }, valueRange = 0.5f..1.25f)
            if (song.bars.size > 1) {
                Text(if (p.from == 1 && p.to == song.bars.size) "Bars: all ${song.bars.size}" else "Bars ${p.from} to ${p.to} of ${song.bars.size}")
                RangeSlider(p.from.toFloat()..p.to.toFloat(), { p.from = it.start.roundToInt(); p.to = max(p.from, it.endInclusive.roundToInt()) },
                    Modifier.semantics { contentDescription = "Bars to play" }, valueRange = 1f..song.bars.size.toFloat())
            }
            Toggle("Repeat", p.loop) { p.loop = it }
            if (song.steady) Toggle("Click along", p.click) { p.click = it }

            Heading("Volume")
            Text("Your part")
            Slider(p.mine, { p.mine = it }, Modifier.semantics { contentDescription = "Your part's volume" })
            if (song.parts.size > 1 || p.recorded) {
                Text(if (p.recorded) "The recording" else "The other parts")
                Slider(p.others, { p.others = it }, Modifier.semantics { contentDescription = if (p.recorded) "The recording's volume" else "The other parts' volume" })
            }
            if (p.drill == null && (live.server != null || live.lessons.of(song.item.id).isNotEmpty())) Exercises(live, p)
            val before = live.takes.all.filter { it.song == song.item.id && it.score != null && if (p.drill == null) !it.drill else it.part == p.drill.id }
            if (before.isNotEmpty()) {
                Heading("Your progress")
                ProgressView(before.reversed().map { it.exact ?: it.score!!.toDouble() }, p.drill == null && live.server != null)
                for (t in before.take(5)) Row(Modifier.fillMaxWidth().heightIn(min = 48.dp), Arrangement.spacedBy(12.dp), Alignment.CenterVertically) {
                    Column(Modifier.weight(1f)) { Text(t.how); Muted(takeDate(LocalContext.current, t)) }
                    Text("${t.score}", style = MaterialTheme.typography.titleLarge)
                }
            }
            if (p.drill == null) DeleteAct("Delete this song", "Delete ${song.item.title}?", "The song is removed from this phone. Your takes of it stay." + if (live.server != null) " It also stays on the server." else "") { live.delete(song.item); back() }
        }
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Act("Hear it", Modifier.weight(1f).height(60.dp), live.running) { live.play(p, listen = true) }
            Act(if (live.report == null) "▶ Start" else "▶ Again", Modifier.weight(1.6f).height(60.dp), live.running, c.play) { live.play(p) }
        }
    }
}

/** What the server's tutor wrote about takes of this song, and asking it for more. */
@Composable
private fun Exercises(live: Live, p: Practice) {
    Heading("Exercises")
    val id = p.song.item.id
    val lessons = live.lessons.of(id)
    var older by remember { mutableStateOf(false) }
    for (l in if (older) lessons else lessons.take(1)) {
        if (l.feedback.isNotEmpty()) Text(l.feedback)
        for (d in l.drills) {
            val best = live.takes.all.filter { it.part == d.id }.mapNotNull { it.score }.maxOrNull()
            ListRow(d.title, d.notation, best?.let { "$it" }, best?.let { "Best score $it of 100" }) { live.practise(d, l, p) }
        }
        if (l.drills.isEmpty()) Muted("None of its exercises passed the check.")
    }
    if (lessons.size > 1) TextButton({ older = !older }, Modifier.heightIn(min = 52.dp)) { Text(if (older) "Show only the newest" else "Show ${lessons.size - 1} older") }
    if (live.server == null) return
    val take = live.takes.all.find { it.song == id && !it.drill && it.score != null && it.kind != Kind.CHORDS }
    if (live.asking != null) Muted(if (live.asking == id) "Your exercises are being written. That can take several minutes; you can play meanwhile." else "Exercises for another song are being written.")
    else if (take != null) Act("Exercises from my last take", Modifier.fillMaxWidth()) { live.askForExercises(take) }
    else Muted("Play the song, and the tutor on your server writes exercises from what went wrong. Not for chords.")
}

/** Scores of takes, oldest first; with [levels], also how they move the level of the exercises. The list of takes follows it. */
@Composable
fun ProgressView(scores: List<Double>, levels: Boolean) = Column(Modifier.fillMaxWidth(), Arrangement.spacedBy(8.dp)) {
    val c = LocalColours.current
    val last = scores.takeLast(5)
    Text("Best ${scores.max().roundToInt()}. " + if (scores.size > 1) "Average of the last ${last.size}: ${last.average().roundToInt()}." else "One take so far.")
    if (levels) level(scores).let { (l, next) -> Text("Exercises at level $l of 5"); Muted(next) }
    if (scores.size < 2) return@Column
    val shown = scores.takeLast(40)  // more can't be told apart on a phone
    val measure = rememberTextMeasurer()
    Canvas(Modifier.fillMaxWidth().height(170.dp).semantics { contentDescription = "Scores of the last ${shown.size} takes, from ${shown.first().roundToInt()} to ${shown.last().roundToInt()}" }) {
        val left = 34.dp.toPx(); val top = 12.dp.toPx(); val foot = 24.dp.toPx(); val right = size.width - 10.dp.toPx()
        fun x(i: Int) = left + (right - left) * i / (shown.size - 1)
        fun y(v: Double) = top + (1 - v / 100).toFloat() * (size.height - top - foot)
        fun text(s: String) = measure.measure(s, TextStyle(fontFamily = FONT, fontSize = (13 / fontScale).sp, color = c.muted), maxLines = 1, softWrap = false)
        for (v in listOf(0, 50, 85, 100)) {
            drawLine(c.line, Offset(left, y(v.toDouble())), Offset(right, y(v.toDouble())), 1.dp.toPx())
            text("$v").let { drawText(it, topLeft = Offset(left - it.size.width - 6.dp.toPx(), y(v.toDouble()) - it.size.height / 2)) }
        }
        for (i in 1 until shown.size) drawLine(c.text, Offset(x(i - 1), y(shown[i - 1])), Offset(x(i), y(shown[i])), 2.dp.toPx(), StrokeCap.Round)
        for (i in shown.indices) { drawCircle(c.app, 6.dp.toPx(), Offset(x(i), y(shown[i]))); drawCircle(c.text, 4.dp.toPx(), Offset(x(i), y(shown[i]))) }
        text(if (shown.size < scores.size) "Take ${scores.size - shown.size + 1}" else "Take 1").let { drawText(it, topLeft = Offset(left, size.height - it.size.height)) }
        text("Take ${scores.size}").let { drawText(it, topLeft = Offset(right - it.size.width, size.height - it.size.height)) }
    }
}

/** One step down, what it is now, one step up. */
@Composable
private fun Stepper(now: String, what: String, down: Boolean, up: Boolean, move: (Int) -> Unit) = Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(12.dp), Alignment.CenterVertically) {
    Act("−", Modifier.semantics { contentDescription = "Lower the $what" }, down) { move(-1) }
    Text(now, Modifier.weight(1f), textAlign = TextAlign.Center)
    Act("+", Modifier.semantics { contentDescription = "Raise the $what" }, up) { move(1) }
}

@Composable
private fun Toggle(label: String, on: Boolean, change: (Boolean) -> Unit) =
    Row(Modifier.fillMaxWidth().heightIn(min = 48.dp).toggleable(on, role = Role.Switch, onValueChange = change), Arrangement.SpaceBetween, Alignment.CenterVertically) {
        Text(label); Switch(on, null)
    }

/** The part to play, moving towards the line where it is now: pale while it is due, gold once it was right. A wrong note shows where it was. */
@Composable
private fun Lane(live: Live, p: Practice, modifier: Modifier) {
    val c = LocalColours.current
    val part = live.mine!!
    val measure = rememberTextMeasurer(128)
    val chords = live.kind == Kind.CHORDS && p.chords.isNotEmpty()
    val tab = live.kind == Kind.GUITAR && !chords && part.notes.all { guitarSpot(it.pitch) != null }  // as guitarists read it: strings and frets
    val all = remember(part, p.chords, live.kind, live.key) { due(live, p) }
    val pitch = remember(part) { part.notes.associate { it.id to it.pitch } }
    val lo = remember(part) { part.notes.minOf { it.pitch } - 1 }
    val hi = remember(part) { max(part.notes.maxOf { it.pitch } + 1, lo + 8) }
    val short = remember(all) { all.map { it.end - it.start }.sorted()[all.size / 5] }
    val marks = live.report?.notes?.toMap()
    Canvas(modifier.background(c.panel).clipToBounds().semantics { contentDescription = "The notes of ${part.name}" }) {
        live.clock  // read here: a new moment draws again
        val on = live.doing == Live.SONG
        val now = if (on) live.songTime ?: p.start else p.start
        fun text(s: String, size: Float, color: Color) = measure.measure(s, TextStyle(fontFamily = FONT, fontSize = (size / density / fontScale).sp, fontWeight = FontWeight.Bold, color = color), maxLines = 1, softWrap = false)
        val foot = 26.dp.toPx()
        val top = (if (p.chords.isEmpty() || chords) 4 else 34).dp.toPx()
        val gutter = if (tab) 28.dp.toPx() else 0f
        // Wide enough that most notes have room for their name, and never less than two seconds ahead.
        val perSec = (46.dp.toPx() / max(short, 0.05).toFloat()).coerceIn(size.width / 6, size.width / 2.8f)
        val line = gutter + (size.width - gutter) * 0.22f
        fun x(t: Double) = line + ((t - now) * perSec).toFloat()
        val rows = when { chords -> 1; tab -> 6; else -> hi - lo + 1 }
        val row = (size.height - top - foot) / rows
        fun y(m: Double): Float = top + row * when {
            chords -> 0.5f
            tab -> (guitarSpot(m.roundToInt())?.first ?: if (m < 40) 6 else 1) - 0.5f
            else -> (hi - m).toFloat() + 0.5f
        }
        val h = if (chords) minOf(row * 0.7f, 96.dp.toPx()) else row.coerceIn(30.dp.toPx(), 48.dp.toPx()) * 0.86f

        if (tab) for (s in 1..6) drawLine(c.control, Offset(gutter, top + row * (s - 0.5f)), Offset(size.width, top + row * (s - 0.5f)), 1.dp.toPx())
        for (b in p.song.bars) if (x(b.start) in gutter..size.width) {
            drawLine(c.control, Offset(x(b.start), top), Offset(x(b.start), size.height), 1.dp.toPx())
            drawText(text("${b.number}", 15.dp.toPx(), c.muted), topLeft = Offset(x(b.start) + 4.dp.toPx(), size.height - foot + 2.dp.toPx()))
        }
        if (!chords) for (k in p.chords) if (x(k.end) > 0 && x(k.start) < size.width)
            drawText(text(k.symbol, 20.dp.toPx(), if (now >= k.start && now < k.end) c.text else c.muted), topLeft = Offset(max(x(k.start) + 4.dp.toPx(), gutter + 4.dp.toPx()), 4.dp.toPx()))
        drawLine(c.text, Offset(line, top), Offset(line, size.height - foot), 3.dp.toPx())

        for (n in all) if (x(n.end) > gutter && x(n.start) < size.width) {
            val mark = marks?.get(n.id)
            val hit = on && n.id in live.hits
            val gone = on && !hit && !chords && n.end < now - 0.15
            val at = Offset(x(n.start) + 1, y((pitch[n.id] ?: 0).toDouble()) - h / 2)
            val box = Size(max((n.end - n.start).toFloat() * perSec - 4, 6f), h)
            val round = CornerRadius(5.dp.toPx())
            val hollow = gone || mark == Mark.MISSED
            if (hollow) {
                drawRoundRect(c.panel, at, box, round)  // over the string
                drawRoundRect(c.muted, at, box, round, Stroke(2.dp.toPx()))
            } else drawRoundRect(if (hit) c.steady else mark?.let { colour(it, c) } ?: c.due, at, box, round)
            // The name at the note's start, smaller if it must be, else left out: never cut off.
            var name = text(if (tab) "${guitarSpot(pitch[n.id]!!)!!.second}" else n.word, h * 0.66f, if (hollow) c.muted else c.app)
            val room = box.width - 6.dp.toPx()
            if (name.size.width > room) name = text(if (tab) "${guitarSpot(pitch[n.id]!!)!!.second}" else n.word, h * 0.66f * room / name.size.width, if (hollow) c.muted else c.app)
            if (name.size.height >= 13.dp.toPx()) drawText(name, topLeft = Offset(max(at.x + 4.dp.toPx(), minOf(gutter + 4.dp.toPx(), at.x + box.width - name.size.width - 3.dp.toPx())), at.y + (h - name.size.height) / 2))
        }
        if (tab) {
            drawRect(c.panel, size = Size(gutter, size.height))
            for (s in 1..6) text("EBGDAE"[s - 1].toString(), 17.dp.toPx(), c.muted).let { drawText(it, topLeft = Offset(6.dp.toPx(), top + row * (s - 0.5f) - it.size.height / 2)) }
        }
        // Only what was wrong is drawn as a line: a right note shows by turning gold.
        if (on && !chords && !live.listening) {
            var last: Heard? = null
            for (g in live.trail.toList()) {
                val a = last
                val t = g?.songTime
                last = if (g != null && g.settled && t != null && part.notes.none { t >= it.start - 0.1 && t < it.start + it.dur + 0.1 && abs(g.midi - it.pitch) < 0.5 }) g else null
                val b = last ?: continue
                if (a == null || b.songTime!! <= a.songTime!! || b.songTime - a.songTime > 0.2 || x(a.songTime) < gutter) continue
                drawLine(c.bend, Offset(x(a.songTime), y(a.midi).coerceIn(top, size.height - foot)), Offset(x(b.songTime), y(b.midi).coerceIn(top, size.height - foot)), 6.dp.toPx(), StrokeCap.Round)
            }
        }
    }
}

/** String (1 is the high E) and fret, nearest the nut. */
internal fun guitarSpot(pitch: Int): Pair<Int, Int>? =
    GUITAR.withIndex().filter { pitch - it.value in 0..19 }.minByOrNull { pitch - it.value }?.let { 6 - it.index to pitch - it.value }

/** A note as its player says it, and how it is played. */
private fun label(pitch: Int, live: Live) = if (live.kind == Kind.HARMONICA) harpSpot(pitch, live.key)?.let { harpTab(it.hole, it.draw, it.bend) } ?: letter(pitch) else letter(pitch)
private fun how(pitch: Int, live: Live) = when (live.kind) {
    Kind.HARMONICA -> harpSpot(pitch, live.key)?.let { "${if (it.draw) "Draw" else "Blow"}, ${letter(pitch)}" } ?: "Not on this harp"
    Kind.GUITAR -> guitarSpot(pitch)?.let { (s, f) -> "String $s, ${if (f == 0) "open" else "fret $f"}" } ?: "Too low or high"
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
