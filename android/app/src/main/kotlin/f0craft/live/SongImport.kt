package f0craft.live

import org.json.JSONArray
import org.json.JSONObject
import org.w3c.dom.Element
import org.xml.sax.InputSource
import java.io.ByteArrayInputStream
import java.io.StringReader
import java.util.UUID
import java.util.zip.ZipInputStream
import javax.xml.parsers.DocumentBuilderFactory
import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow

// MIDI files and MusicXML scores -> UMDS documents, as core/midi_file.py and core/musicxml_file.py
// make them; those explain the rules. Change both together: SongImportTest compares the two.

class Unreadable(message: String) : Exception(message)

private fun obj(vararg p: Pair<String, Any?>) = JSONObject().apply { for ((k, v) in p) put(k, v ?: JSONObject.NULL) }
private fun <T> List<T>.json() = JSONArray().also { a -> forEach { a.put(it) } }

fun importSong(data: ByteArray, filename: String): JSONObject {
    val title = filename.substringBeforeLast('.').ifEmpty { "Song" }
    return (if (data.size >= 4 && String(data, 0, 4, Charsets.ISO_8859_1) == "MThd") MidiSong(data).document(title) else Score(data).document(title))
        .put("song_id", UUID.nameUUIDFromBytes(data).toString())  // the same file is the same song, also after installing the app anew
}

private fun document(title: String, artist: String?, seconds: Double, type: String, tempo: JSONObject?, key: JSONObject?, meter: JSONObject?, tracks: List<JSONObject>) = obj(
    "schema_version" to "1.0.0", "generator" to "f0craft-android", "song_id" to "",
    "metadata" to obj("title" to title, "artist" to artist, "duration_sec" to seconds, "source_type" to type, "source_uri" to null, "sample_rate" to 48000),
    "global_analysis" to obj("tempo" to tempo, "key" to key, "time_signature" to meter), "tracks" to tracks.json())

private class N(val pitch: Int, val start: Double, var dur: Double, val velocity: Int?)

private fun notes(ns: List<N>, source: String) = ns.sortedWith(compareBy({ it.start }, { it.pitch })).mapIndexed { i, n ->
    obj("note_id" to "n_%04d".format(i + 1), "pitch_midi" to n.pitch, "cents_offset" to 0.0, "start_sec" to n.start, "duration_sec" to n.dur,
        "velocity" to n.velocity, "confidence" to 1.0, "source" to source)
}.json()

private fun part(id: String, program: Int, ns: List<N>, source: String) = obj("track_id" to id, "role" to "melody", "instrument" to "gm_program_$program",
    "provenance" to "human_verified", "algorithm" to source, "notes" to notes(ns, source))

private val SHARPS = listOf("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")
private val FLATS = listOf("C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B")

// --- MIDI ---

private class MidiSong(private val d: ByteArray) {
    private class Event(val tick: Long, val status: Int, val a: Int, val b: Int, val meta: ByteArray?)
    private var at = 0

    private fun byte() = if (at < d.size) d[at++].toInt() and 255 else throw Unreadable("The MIDI file ends in the middle.")
    private fun number(bytes: Int): Int { var v = 0; repeat(bytes) { v = v shl 8 or byte() }; return v }
    private fun length(): Int { var v = 0; repeat(4) { val b = byte(); v = v shl 7 or (b and 127); if (b < 128) return v }; return v }
    private fun take(n: Int): ByteArray { if (n < 0 || n > d.size - at) throw Unreadable("The MIDI file ends in the middle."); at += n; return d.copyOfRange(at - n, at) }

    private fun track(end: Int): List<Event> {
        val out = mutableListOf<Event>()
        var tick = 0L
        var running = 0
        while (at < end) {
            tick += length()
            var status = byte()
            if (status < 128) { if (running == 0) throw Unreadable("The MIDI file has an event without a kind."); at--; status = running } else if (status < 0xF0) running = status
            when {
                status == 0xFF -> { val kind = byte(); out += Event(tick, status, kind, 0, take(length())) }
                status >= 0xF0 -> take(length())
                status and 0xF0 in setOf(0xC0, 0xD0) -> out += Event(tick, status, byte() and 127, 0, null)
                else -> out += Event(tick, status, byte() and 127, byte() and 127, null)
            }
        }
        return out
    }

    fun document(title: String): JSONObject {
        at = 4
        val header = number(4)
        val type = number(2); number(2)
        val division = number(2)
        if (type > 1) throw Unreadable("This MIDI file holds several separate songs. Export one of them by itself.")
        if (division == 0 || division >= 0x8000) throw Unreadable("This MIDI file counts in film frames, not in beats.")
        at = 8 + header
        val events = mutableListOf<Event>()
        while (at + 8 <= d.size) {
            val name = String(take(4), Charsets.ISO_8859_1)
            val size = number(4)
            if (size < 0 || size > d.size - at) throw Unreadable("The MIDI file ends in the middle.")
            val end = at + size
            if (name == "MTrk") events += track(end)
            at = end
        }
        var tempo = 500_000
        var last = 0L
        var t = 0.0
        var bpm: Double? = null
        var meter: Pair<Int, Int>? = null
        var key: JSONObject? = null
        val programs = mutableMapOf<Int, Int>()
        val held = mutableMapOf<Int, ArrayDeque<Pair<Double, Int>>>()
        val parts = sortedMapOf<Int, MutableList<N>>()
        for (e in events.sortedBy { it.tick }) {  // stable: tracks in the file's order at one moment
            t += (e.tick - last) * 1e-6 * tempo / division
            last = e.tick
            val channel = e.status and 15
            val on = e.status and 0xF0 == 0x90 && e.b > 0
            if (e.meta != null) {
                val m = e.meta.map { it.toInt() and 255 }
                if (e.a == 0x51 && m.size >= 3) { tempo = m[0] shl 16 or (m[1] shl 8) or m[2]; if (tempo > 0) bpm = bpm ?: (60e6 / tempo) }
                if (e.a == 0x58 && m.size >= 2 && meter == null && m[0] > 0 && m[1] <= 5) meter = m[0] to (1 shl m[1])
                if (e.a == 0x59 && m.size >= 2 && key == null) {
                    val fifths = e.meta[0].toInt()
                    val minor = m[1] == 1
                    if (fifths in -7..7) {
                        val root = (if (fifths < 0) FLATS else SHARPS)[(fifths * 7 + if (minor) 9 else 0).mod(12)]
                        key = obj("root" to root, "mode" to if (minor) "minor" else "major", "confidence" to 1.0, "source" to "midi_file")
                    }
                }
            } else if (e.status and 0xF0 == 0xC0) programs.putIfAbsent(channel, e.a)
            else if (channel != 9 && e.status and 0xE0 == 0x80) {
                val k = held.getOrPut(channel * 128 + e.a) { ArrayDeque() }
                if (on) k += t to e.b
                else k.removeFirstOrNull()?.let { (start, v) -> parts.getOrPut(channel) { mutableListOf() } += N(e.a, start, t - start, v) }
            }
        }
        if (parts.isEmpty()) throw Unreadable("This MIDI file has no notes, except perhaps drums.")
        return document(title, null, t, "midi_file", bpm?.let { obj("bpm" to it, "confidence" to 1.0, "source" to "midi_file") }, key,
            meter?.let { obj("numerator" to it.first, "denominator" to it.second, "confidence" to 1.0, "source" to "midi_file") },
            parts.map { (ch, ns) -> part("midi_ch${ch + 1}", programs[ch] ?: 0, ns, "midi_file") })
    }
}

// --- MusicXML ---

private fun Element.kids(): List<Element> = (0 until childNodes.length).mapNotNull { childNodes.item(it) as? Element }
private fun Element.all(path: String): List<Element> = path.split('/').fold(listOf(this)) { from, name -> from.flatMap { e -> e.kids().filter { it.tagName == name } } }
private fun Element.first(path: String) = all(path).firstOrNull()
private fun Element.text(path: String) = first(path)?.textContent
private fun Element.attr(name: String) = if (hasAttribute(name)) getAttribute(name) else null

private fun num(text: String?, what: String): Double {
    val v = text?.trim()?.toDoubleOrNull()
    if (v == null || !v.isFinite() || abs(v) > 1e7) throw Unreadable("The score can't be read: $what is \"${text ?: "missing"}\".")
    return v
}
private fun int(text: String?, what: String) = num(text, what).toInt()

/** What all parts together say about one written measure. Offsets are in quarter notes. */
class Measure(
    var forward: Boolean = false, var backward: Int = 0, var ending: Set<Int> = emptySet(), var segno: Boolean = false, var coda: Boolean = false,
    var tocoda: Boolean = false, var dacapo: Boolean = false, var dalsegno: Boolean = false, var fine: Boolean = false,
) {
    var length = 0.0
    var meter: Pair<Int, Int>? = null
    var implicit = false
    val tempos = sortedMapOf<Double, Double>()
    val chords = sortedMapOf<Double, JSONObject?>()  // null: "no chord"
    var mark: String? = null
}

private const val MAX_FILE = 64 shl 20  // bytes, unpacked
fun java.io.InputStream.readSong(): ByteArray {
    val out = java.io.ByteArrayOutputStream()
    val buf = ByteArray(1 shl 16)
    while (true) { val n = read(buf); if (n < 0) return out.toByteArray(); out.write(buf, 0, n); if (out.size() > MAX_FILE) throw Unreadable("This file is too large for a song.") }
}
private const val MAX_MEASURES = 20_000

/** Written measures in the order they are played. */
fun playOrder(ms: List<Measure>): List<Int> {
    val last = IntArray(ms.size)  // the highest ending number in the run of endings a measure belongs to
    for (i in ms.indices) if (ms[i].ending.isNotEmpty() && last[i] == 0) {
        var j = i
        while (j < ms.size && ms[j].ending.isNotEmpty()) j++
        last.fill((i until j).maxOf { ms[it].ending.max() }, i, j)
    }
    val segno = max(0, ms.indexOfFirst { it.segno })
    val coda = ms.indexOfLast { it.coda }
    val order = mutableListOf<Int>()
    var i = 0
    var start = 0
    var turn = 1
    var jumped = false
    while (i < ms.size) {
        val m = ms[i]
        if (m.forward && i != start) { start = i; turn = 1 }
        if (m.ending.isNotEmpty() && (if (jumped) last[i] else turn) !in m.ending) { i++; continue }
        order += i
        if (order.size > MAX_MEASURES) throw Unreadable("The score is too long: over $MAX_MEASURES measures with its repeats.")
        if (jumped && m.fine) break
        if (jumped && m.tocoda && coda > i) { i = coda; start = coda; turn = 1; continue }
        if (m.backward > 0 && !jumped) {
            if (turn < max(m.backward, last[i])) { turn++; i = start; continue }
            start = i + 1; turn = 1
        } else if (m.ending.isNotEmpty() && (i + 1 == ms.size || ms[i + 1].ending.isEmpty())) { start = i + 1; turn = 1 }
        if (!jumped && (m.dacapo || m.dalsegno)) { jumped = true; i = if (m.dalsegno) segno else 0; continue }
        i++
    }
    return order
}

private class Score(data: ByteArray) {
    private class W(val on: Double, val dur: Double, val pitch: Int, val stop: Boolean, val start: Boolean)

    private val root = parse(data)
    private val measures = mutableListOf<Measure>()
    private var key: JSONObject? = null

    private fun parse(given: ByteArray): Element {
        var data = given
        if (data.size > 2 && data[0] == 'P'.code.toByte() && data[1] == 'K'.code.toByte()) {  // .mxl: a zip whose container names the score
            fun read(name: String): ByteArray? = ZipInputStream(ByteArrayInputStream(given)).use { z ->
                generateSequence { z.nextEntry }.find { it.name == name }?.let { z.readSong() }
            }
            data = try {
                val container = xml(read("META-INF/container.xml") ?: throw Unreadable("This .mxl file can't be read."))
                read(container.first("rootfiles/rootfile")?.attr("full-path") ?: "")
            } catch (e: java.io.IOException) { null } ?: throw Unreadable("This .mxl file can't be read.")
        }
        val e = xml(data)
        if (e.tagName == "score-timewise") throw Unreadable("This score is in the timewise layout. Export it as score-partwise MusicXML.")
        if (e.tagName != "score-partwise") throw Unreadable("This is not a MIDI file or a MusicXML score.")
        return e
    }

    private fun xml(data: ByteArray): Element {
        if (String(data, Charsets.ISO_8859_1).contains("<!ENTITY")) throw Unreadable("The score can't be read: it declares XML entities.")
        return try {
            DocumentBuilderFactory.newInstance().newDocumentBuilder().apply {
                setEntityResolver { _, _ -> InputSource(StringReader("")) }  // the DTD a score names is on the web: never fetched
                setErrorHandler(null)
            }.parse(ByteArrayInputStream(data)).documentElement
        } catch (e: org.xml.sax.SAXException) { throw Unreadable("This is not a MIDI file or a MusicXML score.") }
        catch (e: java.io.IOException) { throw Unreadable("This is not a MIDI file or a MusicXML score.") }
    }

    private fun pitchClass(step: String?, alter: String?, transpose: Int): String {
        val s = STEPS[step] ?: throw Unreadable("The score can't be read: note name \"$step\".")
        val a = int(alter?.ifEmpty { null } ?: "0", "alter")
        return (if (a < 0) FLATS else SHARPS)[(s + a + transpose).mod(12)]
    }

    private fun metronome(m: Element): Double? {
        val rate = Regex("\\d+(\\.\\d+)?").find(m.text("per-minute") ?: "") ?: return null
        val unit = UNITS[m.text("beat-unit") ?: ""] ?: return null
        return num(rate.value, "tempo") * unit * (2 - 0.5.pow(min(m.all("beat-unit-dot").size, 4)))
    }

    private fun degrees(h: Element, kind: Pair<String, String>): Pair<String, String> {
        var (suffix, quality) = kind
        var detail = ""
        for (d in h.all("degree")) {
            val n = int(d.text("degree-value"), "a chord degree")
            val alter = int(d.text("degree-alter")?.ifEmpty { null } ?: "0", "a chord degree")
            if (n !in 1..13 || alter !in -2..2) throw Unreadable("The score can't be read: chord degree $n altered by $alter.")
            val sign = if (alter > 0) "#".repeat(alter) else "b".repeat(-alter)
            val how = d.text("degree-type")
            if (how == "add" && n == 7 && alter == 0 && quality.startsWith("sus")) { suffix = "7$suffix"; quality = "7$quality" }
            else if (how == "subtract") detail += "no$n"
            else detail += if (sign.isNotEmpty()) sign + n else "add$n"
        }
        return (suffix + if (detail.isNotEmpty() && detail[0] in "#b" && suffix.isEmpty()) "($detail)" else detail) to quality + detail
    }

    private fun readPart(p: Element): List<List<W>> {
        var divisions = 1.0
        var transpose = 0
        var ending = emptySet<Int>()
        return p.all("measure").mapIndexed { i, el ->
            if (i == measures.size) measures += Measure()
            val m = measures[i]
            val notes = mutableListOf<W>()
            m.implicit = m.implicit || el.attr("implicit") == "yes"
            var at = 0.0
            var onset = 0.0
            var end = 0.0
            fun duration(x: Element) = max(0.0, num(x.text("duration"), "a duration") / divisions)
            fun sound(s: Element) {
                s.attr("tempo")?.ifEmpty { null }?.let { val b = num(it, "tempo"); if (b > 0) m.tempos[at] = b }
                m.dacapo = m.dacapo || s.attr("dacapo") == "yes"
                m.fine = m.fine || s.hasAttribute("fine")
                m.dalsegno = m.dalsegno || s.hasAttribute("dalsegno")
                m.tocoda = m.tocoda || s.hasAttribute("tocoda")
                m.segno = m.segno || s.hasAttribute("segno")
                m.coda = m.coda || s.hasAttribute("coda")
            }
            for (x in el.kids()) {
                when (x.tagName) {
                    "attributes" -> {
                        x.text("divisions")?.let { divisions = num(it, "divisions"); if (divisions <= 0) throw Unreadable("The score can't be read: divisions must be positive.") }
                        x.first("transpose")?.let { t ->
                            transpose = int(t.text("chromatic")?.ifEmpty { null } ?: "0", "transpose") + 12 * int(t.text("octave-change")?.ifEmpty { null } ?: "0", "transpose")
                        }
                        x.first("time")?.takeIf { it.first("beats") != null }?.let { t ->
                            val n = t.text("beats")!!.split("+").sumOf { int(it, "the meter") }  // 3+2 / 8
                            val den = int(t.text("beat-type"), "the meter")
                            if (n !in 1..64 || den !in setOf(1, 2, 4, 8, 16, 32)) throw Unreadable("The score can't be read: meter $n/$den.")
                            m.meter = n to den
                        }
                        x.first("key")?.takeIf { it.first("fifths") != null && key == null }?.let { k ->
                            val fifths = int(k.text("fifths"), "the key")
                            val mode = k.text("mode")
                            val pc = fifths * 7 + (if (mode == "minor") 9 else 0) + transpose
                            key = obj("root" to (if (fifths < 0) FLATS else SHARPS)[pc.mod(12)], "mode" to if (mode == "minor") "minor" else "major",
                                "confidence" to if (mode == "major" || mode == "minor") 1.0 else 0.5, "source" to SOURCE)
                        }
                    }
                    "note" -> if (x.first("grace") == null && x.first("cue") == null) {
                        val dur = duration(x)
                        if (x.first("chord") == null) { onset = at; at += dur }  // else it sounds with the note before it
                        x.first("pitch")?.let { p1 ->
                            val step = STEPS[p1.text("step")] ?: throw Unreadable("The score can't be read: note name \"${p1.text("step")}\".")
                            val midi = 12 * (int(p1.text("octave"), "an octave") + 1) + step + transpose + Math.rint(num(p1.text("alter")?.ifEmpty { null } ?: "0", "alter")).toInt()
                            if (midi !in 0..127) throw Unreadable("The score can't be read: a note is out of range.")
                            val ties = x.all("tie").map { it.attr("type") }
                            notes += W(onset, dur, midi, "stop" in ties, "start" in ties)
                        }
                    }
                    "backup" -> at = (at - duration(x)).let { if (it < 1e-9) 0.0 else it }
                    "forward" -> at += duration(x)
                    "direction" -> {
                        val s = x.first("sound")
                        s?.let(::sound)
                        if (s?.attr("tempo").isNullOrEmpty()) x.first("direction-type/metronome")?.let(::metronome)?.takeIf { it > 0 }?.let { m.tempos[at] = it }
                        m.segno = m.segno || x.first("direction-type/segno") != null
                        // A coda sign with "to coda" on it is where to leave, not where to land.
                        m.coda = m.coda || x.first("direction-type/coda") != null && s?.hasAttribute("tocoda") != true
                        x.text("direction-type/rehearsal")?.trim()?.ifEmpty { null }?.let { if (m.mark == null) m.mark = it }
                    }
                    "sound" -> sound(x)
                    "harmony" -> x.text("kind")?.ifEmpty { null }?.let { kind ->
                        val where = max(0.0, at + num(x.text("offset")?.ifEmpty { null } ?: "0", "a chord's offset") / divisions)
                        if (kind == "none") m.chords[where] = null
                        else if (x.first("root") != null) {
                            val r = pitchClass(x.text("root/root-step"), x.text("root/root-alter"), transpose)
                            val bass = x.first("bass")?.let { pitchClass(x.text("bass/bass-step"), x.text("bass/bass-alter"), transpose) }
                            val (suffix, quality) = degrees(x, KINDS[kind] ?: ((x.first("kind")!!.attr("text")?.ifEmpty { null } ?: "($kind)") to kind))
                            m.chords[where] = obj("symbol" to r + suffix + if (bass != null) "/$bass" else "", "root" to r, "quality" to quality, "bass" to bass)
                        }
                    }
                    "barline" -> {
                        x.first("repeat")?.let { r ->
                            if (r.attr("direction") == "forward") m.forward = true else m.backward = max(2, int(r.attr("times") ?: "2", "a repeat count"))
                        }
                        x.first("ending")?.let { e ->
                            if (e.attr("type") == "start") {
                                ending = Regex("\\d{1,3}").findAll(e.attr("number") ?: "").map { it.value.toInt() }.toSet()
                                m.ending = ending
                            } else { m.ending = m.ending.ifEmpty { ending }; ending = emptySet() }
                        }
                    }
                }
                end = max(end, at)
            }
            m.ending = m.ending.ifEmpty { ending }
            if (end > 256) throw Unreadable("The score can't be read: measure ${i + 1} is ${end.toInt()} quarter notes long.")
            m.length = max(m.length, end)
            notes
        }
    }

    fun document(filename: String): JSONObject {
        class Name(val id: String, val program: Int, val percussion: Boolean)
        val names = mutableMapOf<String, Name>()
        val used = mutableSetOf("score")
        for (p in root.all("part-list/score-part")) {
            val base = (Regex("[^A-Za-z0-9]+").replace(p.text("part-name") ?: "", "_").trim('_').ifEmpty { "Part_${names.size + 1}" }).replaceFirstChar { it.uppercaseChar() }
            var name = base
            var k = 2
            while (name in used) name = "${base}_${k++}"
            used += name
            val program = int(p.text("midi-instrument/midi-program")?.ifEmpty { null } ?: "1", "a MIDI program") - 1
            names[p.attr("id") ?: ""] = Name(name, program.coerceIn(0, 127), p.text("midi-instrument/midi-channel") == "10")
        }
        val parts = root.all("part").mapIndexed { i, p -> (names[p.attr("id") ?: ""] ?: Name("Part_${i + 1}", 0, false)) to readPart(p) }

        // Each written measure's meter and tempo: what it says, else what held before it on the page.
        val written = measures.firstOrNull { it.tempos.isNotEmpty() }?.tempos?.values?.first()
        var bpm = written ?: 120.0
        var meter = 4 to 4
        val meters = mutableListOf<Pair<Int, Int>>()
        val speeds = measures.map { m ->
            meter = m.meter ?: meter
            meters += meter
            if (m.length == 0.0) m.length = 4.0 * meter.first / meter.second  // nothing written: a full bar
            (sortedMapOf(0.0 to bpm) + m.tempos).toSortedMap().toList().also { bpm = it.last().second }
        }
        fun seconds(i: Int, q: Double): Double {  // from the start of written measure i to q quarter notes into it
            val s = speeds[i]
            return s.indices.sumOf { k -> max(0.0, min(q, if (k + 1 < s.size) s[k + 1].first else q) - s[k].first) * 60 / s[k].second }
        }
        val order = playOrder(measures)
        val starts = order.runningFold(0.0) { t, i -> t + seconds(i, measures[i].length) }
        val total = starts.last()

        val tracks = mutableListOf<JSONObject>()
        for ((name, byMeasure) in parts) {
            val notes = mutableListOf<N>()
            val tied = mutableMapOf<Int, N>()  // pitch -> the note a tie carries on
            for ((k, i) in order.withIndex()) for (n in byMeasure.getOrNull(i)?.sortedBy { it.on } ?: emptyList()) {
                val a = starts[k] + seconds(i, n.on)
                val b = starts[k] + seconds(i, n.on + n.dur)
                var held = if (n.stop) tied.remove(n.pitch) else null
                if (held != null && abs(held.start + held.dur - a) < 1e-6) held.dur = b - held.start
                else held = N(n.pitch, a, b - a, null).also { notes += it }
                if (n.start) tied[n.pitch] = held
            }
            if (notes.isNotEmpty() && !name.percussion) tracks += part(name.id, name.program, notes, SOURCE)
        }
        if (tracks.isEmpty()) throw Unreadable("The score has no pitched notes.")

        val beats = mutableListOf<JSONObject>()
        val chords = mutableListOf<JSONObject>()
        val sections = mutableListOf<JSONObject>()
        var count = 0  // beats since the last barline that started a bar
        for ((n, i) in order.withIndex()) {
            val m = measures[i]
            val t0 = starts[n]
            val (beatsInBar, den) = meters[i]
            val unit = 4.0 / den
            val size = ceil(m.length / unit - 1e-6).toInt()
            if (n == 0 && m.length < beatsInBar * unit - 1e-6) count = max(0, beatsInBar - size)  // a pickup: counted back from the first full bar
            else if (!m.implicit) count = 0
            for (k in 0 until size) {
                beats += obj("time_sec" to t0 + seconds(i, k * unit), "beat_number" to count % beatsInBar + 1, "is_downbeat" to (count % beatsInBar == 0),
                    "confidence" to 1.0, "source" to SOURCE)
                count++
            }
            for ((q, c) in m.chords) {
                val t = t0 + seconds(i, min(q, m.length))  // an offset can point past the barline
                chords.lastOrNull()?.let { if (!it.has("end_sec")) it.put("end_sec", t) }
                if (c != null) chords += JSONObject(c.toString()).put("chord_id", "ch_%03d".format(chords.size + 1)).put("start_sec", t).put("confidence", 1.0).put("source", SOURCE)
            }
            m.mark?.let {
                sections.lastOrNull()?.put("end_sec", t0)
                sections += obj("section_id" to "sec_%02d".format(sections.size + 1), "label" to it, "start_sec" to t0, "end_sec" to total, "confidence" to 1.0, "source" to SOURCE)
            }
        }
        chords.lastOrNull()?.let { if (!it.has("end_sec")) it.put("end_sec", max(total, it.getDouble("start_sec"))) }
        tracks.add(0, obj("track_id" to "score", "role" to "chords", "instrument" to "score", "provenance" to "human_verified", "algorithm" to SOURCE,
            "beats" to beats.json(), "notes" to JSONArray(), "chords" to chords.json(), "sections" to sections.json()))

        val (num, den) = meters[order[0]]
        val composer = root.all("identification/creator").find { it.attr("type") == "composer" && it.textContent.isNotEmpty() }?.textContent
        val own = (root.text("work/work-title")?.ifEmpty { null } ?: root.text("movement-title") ?: "").trim()
        return document(own.ifEmpty { filename }, composer, total, "musicxml",
            obj("bpm" to (written ?: 120.0), "confidence" to if (written != null) 1.0 else 0.0, "source" to if (written != null) SOURCE else "assumed"), key,
            obj("numerator" to num, "denominator" to den, "confidence" to 1.0, "source" to SOURCE), tracks)
    }

    private companion object {
        const val SOURCE = "musicxml"
        val STEPS = mapOf("C" to 0, "D" to 2, "E" to 4, "F" to 5, "G" to 7, "A" to 9, "B" to 11)
        val UNITS = mapOf("breve" to 8.0, "whole" to 4.0, "half" to 2.0, "quarter" to 1.0, "eighth" to 0.5, "16th" to 0.25, "32nd" to 0.125)
        val KINDS = mapOf(
            "major" to ("" to "maj"), "minor" to ("m" to "min"), "augmented" to ("aug" to "aug"), "diminished" to ("dim" to "dim"),
            "dominant" to ("7" to "7"), "major-seventh" to ("maj7" to "maj7"), "minor-seventh" to ("m7" to "min7"),
            "diminished-seventh" to ("dim7" to "dim7"), "augmented-seventh" to ("aug7" to "aug7"), "half-diminished" to ("m7b5" to "min7b5"),
            "major-minor" to ("mmaj7" to "minmaj7"), "major-sixth" to ("6" to "6"), "minor-sixth" to ("m6" to "min6"), "dominant-ninth" to ("9" to "9"),
            "major-ninth" to ("maj9" to "maj9"), "minor-ninth" to ("m9" to "min9"), "dominant-11th" to ("11" to "11"), "major-11th" to ("maj11" to "maj11"),
            "minor-11th" to ("m11" to "min11"), "dominant-13th" to ("13" to "13"), "major-13th" to ("maj13" to "maj13"), "minor-13th" to ("m13" to "min13"),
            "suspended-second" to ("sus2" to "sus2"), "suspended-fourth" to ("sus4" to "sus4"), "power" to ("5" to "5"))
    }
}
