package f0craft.live

import android.util.Log
import androidx.compose.runtime.mutableStateListOf
import org.json.JSONArray
import org.json.JSONException
import org.json.JSONObject
import java.io.File
import java.io.IOException
import kotlin.math.abs

internal fun JSONArray.objects() = List(length()) { getJSONObject(it) }
internal fun JSONObject.real(name: String) = if (isNull(name)) null else getDouble(name)

/** Written beside its place and then moved there: it is whole, or it isn't there. */
internal fun File.writeWhole(data: ByteArray) {
    val part = File(path + ".part")
    part.outputStream().use { it.write(data); it.fd.sync() }
    if (!part.renameTo(this)) throw IOException("can't write $name")
}

/** [rev]: which version of it the server had when it was fetched; "" if it is only on this phone. */
class SongItem(val id: String, val title: String, val artist: String, val seconds: Int, val at: Long, val rev: String = "")

class SongNote(val id: String, val pitch: Int, val start: Double, val dur: Double, val velocity: Int)
class SongPart(val id: String, val name: String, val notes: List<SongNote>, val json: JSONObject) {
    /** [by] half steps higher. Notes keep their ids, so that marks and reports fit both. */
    fun moved(by: Int): SongPart = if (by == 0) this else SongPart(id, name, notes.map { SongNote(it.id, it.pitch + by, it.start, it.dur, it.velocity) },
        JSONObject(json.toString()).also { j -> for (n in j.getJSONArray("notes").objects()) n.put("pitch_midi", n.getInt("pitch_midi") + by) })
}
class SongChord(val symbol: String, val start: Double, val end: Double)

/** "Am/G" [by] half steps higher: the root and the bass move, the rest is the kind of chord. */
fun movedChord(symbol: String, by: Int) = if (by.mod(12) == 0) symbol else Regex("(^|/)([A-G])([#b♯♭]?)").replace(symbol) { m ->
    m.groupValues[1] + PITCH_CLASSES[(pitchClass(m.groupValues[2] + m.groupValues[3]) + by).mod(12)]
}
private fun pitchClass(name: String) = ("C D EF G A B".indexOf(name[0]) + when (name.getOrNull(1)) { '#', '♯' -> 1; 'b', '♭' -> -1; else -> 0 }).mod(12)
private val PITCH_CLASSES = listOf("C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B")
fun movedChords(track: JSONObject, by: Int) = if (by.mod(12) == 0) track else JSONObject(track.toString()).also { j ->
    for (c in j.getJSONArray("chords").objects()) for (k in listOf("symbol", "root", "bass")) if (c.has(k) && !c.isNull(k)) c.put(k, movedChord(c.getString(k), by))
}

/** How badly notes suit an instrument: those it doesn't have count most, then bends and the far end of the neck. */
private fun trouble(pitch: Int, kind: Kind, key: String): Int = when (kind) {
    Kind.HARMONICA -> harpSpot(pitch, key)?.let { if (it.bend < 0) 5 else 0 } ?: 100
    Kind.GUITAR -> guitarSpot(pitch)?.let { if (it.second > 12) 1 else 0 } ?: 100
    Kind.KEYBOARD -> if (pitch in 21..108) 0 else 100
    else -> 0
}
/** The whole octaves to move notes by so that [kind] plays them best: none, unless that helps. */
fun bestOctave(pitches: List<Int>, kind: Kind, key: String): Int =
    (-5..5).sortedBy { abs(it) }.minBy { o -> pitches.sumOf { trouble(it + 12 * o, kind, key) } }
fun unplayable(pitches: List<Int>, kind: Kind, key: String) = pitches.count { trouble(it, kind, key) == 100 }
/** The harmonica that has the most of these notes, with as few bends as can be; [key] itself unless another is better. */
fun bestHarp(pitches: List<Int>, key: String): String = (listOf(key) + HARP_KEYS).minBy { k ->
    val o = bestOctave(pitches, Kind.HARMONICA, k)
    pitches.sumOf { trouble(it + 12 * o, Kind.HARMONICA, k) }
}
class Bar(val number: Int, val start: Double)

/** A song opened to be played: what its UMDS document says, as the screens need it. */
/** [drill]: an exercise, not a song of its own. */
class Song(val item: SongItem, doc: JSONObject, val recording: File? = null, val drill: Boolean = false) {
    private val tracks = doc.getJSONArray("tracks").objects().filter { it.getString("role") != "user_take" && (drill || !it.getString("track_id").startsWith("drill_")) }
    private val analysis = doc.getJSONObject("global_analysis")
    val seconds = doc.getJSONObject("metadata").getDouble("duration_sec")
    /** 0: nobody knows, so no clicks. */
    val bpm = analysis.optJSONObject("tempo")?.let { if (it.getDouble("confidence") > 0) it.getDouble("bpm") else null } ?: 0.0
    val beats = analysis.optJSONObject("time_signature")?.getInt("numerator") ?: 4
    private val written = tracks.filter { it.getJSONArray("notes").length() > 0 }.map { t ->
        SongPart(t.getString("track_id"), if (drill) "Exercise" else partName(t), t.getJSONArray("notes").objects().map { n ->
            SongNote(n.getString("note_id"), n.getInt("pitch_midi"), n.getDouble("start_sec"), n.getDouble("duration_sec"), if (n.isNull("velocity")) 90 else n.getInt("velocity"))
        }, t)
    }
    /** The track with the chords, if the song has any. */
    val chordTrack: JSONObject? = tracks.find { (it.optJSONArray("chords")?.length() ?: 0) > 0 }
    /** A recording whose notes weren't found: only its chords can be played along to. Their roots stand in for a part. */
    val chordsOnly = written.isEmpty() && chordTrack != null
    val parts = if (!chordsOnly) written else chordTrack!!.getJSONArray("chords").objects().map { c ->
        SongNote(c.getString("chord_id"), 48 + pitchClass(c.getString("root")), c.getDouble("start_sec"), c.getDouble("end_sec") - c.getDouble("start_sec"), 70)
    }.let { roots ->
        listOf(SongPart(chordTrack.getString("track_id"), "Chord roots", roots, JSONObject().put("track_id", chordTrack.getString("track_id")).put("notes", JSONArray().also { a ->
            for (n in roots) a.put(JSONObject().put("note_id", n.id).put("pitch_midi", n.pitch).put("start_sec", n.start).put("duration_sec", n.dur)) })))
    }
    val chords = chordTrack?.getJSONArray("chords")?.objects()?.map { SongChord(pretty(it.getString("symbol")), it.getDouble("start_sec"), it.getDouble("end_sec")) } ?: emptyList()
    /** From the written beats, else counted off at the tempo. */
    val bars: List<Bar> = tracks.firstNotNullOfOrNull { t -> t.optJSONArray("beats")?.takeIf { it.length() > 0 } }
        ?.let { b -> b.objects().filter { it.getBoolean("is_downbeat") }.mapIndexed { i, x -> Bar(i + 1, x.getDouble("time_sec")) } }?.ifEmpty { null }
        ?: if (bpm > 0) generateSequence(0) { it + 1 }.map { Bar(it + 1, it * beats * 60 / bpm) }.takeWhile { it.start < seconds }.toList() else listOf(Bar(1, 0.0))
    val end = maxOf(seconds, parts.maxOfOrNull { p -> p.notes.maxOf { it.start + it.dur } } ?: 0.0)
    fun endOf(bar: Int) = bars.getOrNull(bar)?.start ?: end  // bar: its number, from 1

    /** The song clicks at one tempo; a score that changes tempo would drift away from that. */
    val steady = bpm > 0 && bars.all { b -> ((b.start - bars[0].start) * bpm / 60).let { abs(it - Math.rint(it)) < 0.05 } }
}

private val FAMILIES = listOf("Piano", "Bells and mallets", "Organ", "Guitar", "Bass", "Strings", "Choir and ensemble", "Brass", "Reeds", "Flutes", "Synth lead", "Synth pad",
    "Synth effects", "Folk instruments", "Percussion", "Sound effects")
private fun partName(t: JSONObject): String {
    val id = t.getString("track_id")
    val program = t.getString("instrument").removePrefix("gm_program_").toIntOrNull()
    return if (id.startsWith("midi_ch") && program in 0..127) "${FAMILIES[program!! / 8]} (${id.removePrefix("midi_ch")})" else id.replace('_', ' ')
}

/** The songs on this phone. Each is a UMDS document, as on the desktop, and what the list shows of it. */
class Songs(private val folder: File) {
    val all = mutableStateListOf<SongItem>()

    init {
        folder.mkdirs()
        all += folder.listFiles { f -> f.name.endsWith(LIST) }!!.mapNotNull { f ->
            try { item(f.name.removeSuffix(LIST), JSONObject(f.readText())) } catch (e: JSONException) { Log.w("F0Craft", "unreadable ${f.name}", e); null }
        }.sortedByDescending { it.at }
    }

    private fun item(id: String, j: JSONObject) = SongItem(id, j.getString("title"), j.getString("artist"), j.getInt("seconds"), j.getLong("at"), j.optString("rev"))

    /** Off the main thread. Returns what the list needs; [show] it on the main thread. */
    fun save(doc: JSONObject, rev: String = ""): SongItem {
        val id = doc.getString("song_id")
        val m = doc.getJSONObject("metadata")
        File(folder, "$id.f0c").writeWhole(doc.toString().toByteArray())
        val j = JSONObject().put("title", m.getString("title")).put("artist", if (m.isNull("artist")) "" else m.getString("artist"))
            .put("seconds", m.getDouble("duration_sec").toInt()).put("rev", rev)
            .put("at", all.find { it.id == id }?.at ?: System.currentTimeMillis())
        File(folder, id + LIST).writeWhole(j.toString().toByteArray())
        return item(id, j)
    }
    fun show(i: SongItem) { val at = all.indexOfFirst { it.id == i.id }; if (at >= 0) all[at] = i else all.add(0, i) }
    fun file(i: SongItem) = File(folder, "${i.id}.f0c")
    // ponytail: WAV, 11 MB a minute. FLAC would halve it, if the engine could read it.
    fun recording(id: String) = File(folder, "$id.wav")
    fun open(i: SongItem) = Song(i, JSONObject(file(i).readText()), recording(i.id).takeIf { it.exists() })
    fun delete(i: SongItem) {
        File(folder, i.id + LIST).delete()
        file(i).delete()
        recording(i.id).delete()
        all.removeAll { it.id == i.id }
    }

    private companion object { const val LIST = ".list.json" }
}

/** Where the part's notes lie on a harmonica: the engine prefers that hole when a pitch has two (ui/src/instrument.ts, harpSpot). */
fun harpSpot(midi: Int, key: String): Harp? {
    val off = HARP_KEYS.indexOf(key) - 5
    for (i in 0 until 10) {
        if (HARP_DRAW[i] + off == midi) return Harp(i + 1, true, 0, false)
        if (HARP_BLOW[i] + off == midi) return Harp(i + 1, false, 0, false)
    }
    for (i in 0 until 10) {
        val b = HARP_BLOW[i] + off
        val d = HARP_DRAW[i] + off
        if (d > b && midi > b && midi < d) return Harp(i + 1, true, midi - d, false)
        if (b > d && midi > d && midi < b) return Harp(i + 1, false, midi - b, false)
    }
    return null
}
private val HARP_BLOW = listOf(60, 64, 67, 72, 76, 79, 84, 88, 91, 96)
private val HARP_DRAW = listOf(62, 67, 71, 74, 77, 81, 83, 86, 89, 93)

// --- how it went ---

enum class Mark { HIT, EARLY, LATE, MISSED }
class Report(j: JSONObject) {
    private val s = j.getJSONObject("summary")
    val chords = j.getString("instrument") == "chords"
    val exact = s.getDouble("composite_score")
    val score = Math.rint(exact).toInt()
    val matched = s.getInt("matched")
    val expected = s.getInt("reference_notes")
    val missed = s.getInt("missed")
    val extra = s.getInt("extra")
    val lateMs = s.getJSONObject("timing_ms").real("mean")
    val cents = s.optJSONObject("intonation")?.real("steady_rms_cents")
    /** Each expected note in order: its id in the part, the pass, and what became of it. */
    val notes = j.getJSONArray("notes").objects().map { n ->
        val off = n.optDouble("timing_offset_ms", 0.0).let { if (it.isNaN()) 0.0 else it }
        val onTime = if (chords) 100 else 30  // as the desktop's Review.tsx
        n.getString("ref_note_id").substringBefore('#') to when {
            n.getString("status") == "missed" -> Mark.MISSED
            abs(off) <= onTime -> Mark.HIT
            off < 0 -> Mark.EARLY
            else -> Mark.LATE
        }
    }
}
