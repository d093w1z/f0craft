package f0craft.live

import android.util.Log
import androidx.compose.runtime.mutableStateListOf
import org.json.JSONException
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.time.OffsetDateTime

class Take(val id: String, val at: Long, val kind: Kind?, val key: String, val seconds: Int, val notes: Int, val title: String, val score: Int?, val sound: File,
    val song: String = "", val how: String = "",  // of a take with a song: the song's id, and the part, instrument, speed and bars
    val part: String = "", val exact: Double? = null) {  // the part's id; the score before it was rounded
    val drill get() = part.startsWith("drill_")
}

/** What was played, newest first: for each take its sound, its notes as the engine wrote them, and what the list shows. */
class Takes(private val folder: File) {
    val all = mutableStateListOf<Take>()

    init {
        folder.mkdirs()
        all += folder.listFiles { f -> f.name.endsWith(LIST) }!!.mapNotNull { f ->
            try { read(f.name.removeSuffix(LIST), JSONObject(f.readText())) } catch (e: JSONException) { Log.w("F0Craft", "unreadable ${f.name}", e); null }
        }.sortedByDescending { it.at }
    }

    private fun read(id: String, j: JSONObject) = Take(id, j.getLong("at"), Kind.entries.find { it.id == j.getString("kind") }, j.getString("key"),
        j.getInt("seconds"), j.getInt("notes"), j.optString("title"), if (j.has("score")) j.getInt("score") else null, File(folder, "$id.wav"), j.optString("song"), j.optString("how"),
        j.optString("part"), j.real("exact") ?: j.real("score"))

    /** True once everything is on disk. The list file comes last: without it there is no take, and it is asked for again. */
    fun save(m: JSONObject): Boolean {
        val id = m.getString("take_id")
        if (all.any { it.id == id }) return true
        val from = m.optString("sound_path").takeIf { !m.isNull("sound_path") }?.let(::File)
        val wav = File(folder, "$id.wav")
        // Moved already, if the app ended in the middle of this the last time.
        if (from == null || !from.renameTo(wav) && !wav.exists()) return false
        return try {
            write("$id.take.json", m)
            val takes = m.getJSONObject("takes")
            val notes = takes.keys().asSequence().sumOf { k -> takes.getJSONObject(k).let { (it.optJSONArray("notes")?.length() ?: 0) + (it.optJSONArray("chords")?.length() ?: 0) } }
            keep(id, wav, m.getJSONObject("instrument"), notes, m.optJSONObject("tag"))
        } catch (e: IOException) { Log.w("F0Craft", "take not saved", e); false }
    }

    /** Sounds whose take never ended, because the app was killed: the sound is all there is of them. */
    fun adopt(waiting: File) {
        for (f in waiting.listFiles { f -> f.name.endsWith(".wav") }!!) {
            if (File(waiting, f.nameWithoutExtension + ".json").exists()) continue
            val wav = File(folder, f.name)
            try { if (f.length() <= 44) f.delete() else if (f.renameTo(wav)) keep(f.nameWithoutExtension, wav, JSONObject().put("kind", "").put("key", ""), 0) }
            catch (e: IOException) { Log.w("F0Craft", "take not adopted", e) }
        }
    }

    private fun keep(id: String, wav: File, instrument: JSONObject, notes: Int, tag: JSONObject? = null): Boolean {
        val seconds = ((wav.length() - 44) / 2 / Live.RATE).toInt()
        val j = JSONObject().put("at", wav.lastModified() - seconds * 1000L).put("kind", instrument.getString("kind")).put("key", instrument.getString("key"))
            .put("seconds", seconds).put("notes", notes).put("title", tag?.optString("title") ?: "").put("song", tag?.optString("song_id") ?: "").put("how", tag?.optString("how") ?: "").put("part", tag?.optString("track_id") ?: "")
        write(id + LIST, j)
        all.add(0, read(id, j))
        return true
    }

    fun forServer(t: Take): JSONObject? = File(folder, "${t.id}.take.json").takeIf { it.exists() }?.let { sessionOf(JSONObject(it.readText()), t.at) }

    /** A take of another device, from the server's report of it: its notes and score, but no sound. Off the main thread; [show] it on that. */
    fun received(r: JSONObject, title: String): Take {
        val id = r.getString("session_id")
        val report = r.getJSONObject("report")
        val about = report.optJSONObject("telemetry")
        val inst = about?.optJSONObject("instrument")
        val rate = r.optDouble("playback_rate", 1.0)
        val how = about?.optString("how")?.ifEmpty { null } ?: listOfNotNull(if (r.getString("reference_track_id").startsWith("drill_")) "Exercise" else null, Kind.entries.find { it.id == inst?.optString("kind") }?.label ?: "Computer", if (rate != 1.0) "${Math.round(rate * 100)} % speed" else null).joinToString(", ")
        write("$id.report.json", report)
        val j = JSONObject().put("at", OffsetDateTime.parse(r.getString("created_at")).toInstant().toEpochMilli()).put("kind", inst?.optString("kind") ?: "").put("key", inst?.optString("key") ?: "")
            .put("seconds", 0).put("notes", report.getJSONObject("summary").let { it.getInt("matched") + it.getInt("extra") }).put("title", title).put("song", r.getString("song_id")).put("how", how).put("score", Report(report).score).put("exact", Report(report).exact)
            .put("part", r.getString("reference_track_id"))
        write(id + LIST, j)
        return read(id, j)
    }
    fun show(t: Take) { if (all.none { it.id == t.id }) all.add(all.indexOfFirst { it.at < t.at }.let { if (it < 0) all.size else it }, t) }

    private fun write(name: String, j: JSONObject) = File(folder, name).writeWhole(j.toString().toByteArray())

    fun addReport(id: String, report: JSONObject) {
        write("$id.report.json", report)
        val list = File(folder, id + LIST)
        val j = JSONObject(list.readText()).put("score", Report(report).score).put("exact", Report(report).exact)
        write(id + LIST, j)
        all.indexOfFirst { it.id == id }.let { if (it >= 0) all[it] = read(id, j) }
    }
    fun report(t: Take) = File(folder, "${t.id}.report.json").takeIf { it.exists() }?.let { Report(JSONObject(it.readText())) }

    fun delete(t: Take) {
        File(folder, t.id + LIST).delete()
        File(folder, "${t.id}.take.json").delete()
        File(folder, "${t.id}.report.json").delete()
        t.sound.delete()
        all.remove(t)
    }

    private companion object { const val LIST = ".list.json" }
}
