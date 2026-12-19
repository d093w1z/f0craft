package f0craft.live

import android.util.Log
import androidx.compose.runtime.mutableStateListOf
import org.json.JSONArray
import org.json.JSONException
import org.json.JSONObject
import java.io.File
import java.time.OffsetDateTime

/** One exercise of a lesson: a few notes to be played to the click. */
class Drill(val title: String, val instructions: String, val notation: String, private val bpm: Double, private val track: JSONObject, private val songId: String) {
    val id: String = track.getString("track_id")
    /** To be played like a song. Takes of it belong to the song it is for. */
    fun song(): Song {
        val end = track.getJSONArray("notes").objects().maxOf { it.getDouble("start_sec") + it.getDouble("duration_sec") }
        return Song(SongItem(songId, title, "", end.toInt(), 0), JSONObject().put("metadata", JSONObject().put("duration_sec", end))
            .put("global_analysis", JSONObject().put("tempo", JSONObject().put("bpm", bpm).put("confidence", 1))).put("tracks", JSONArray().put(track)), drill = true)
    }
}

/** What the server's tutor wrote about a take (core/tutor/lesson.py). [kind], [key]: the instrument it is for. */
class Lesson(val id: String, j: JSONObject) {
    val song: String = j.getString("song_id")
    val at = OffsetDateTime.parse(j.getString("created_at")).toInstant().toEpochMilli()
    val feedback: String = j.optString("feedback")
    val kind = j.optJSONObject("instrument")?.optString("kind").let { k -> Kind.entries.find { it.id == k } }
    val key: String = j.optJSONObject("instrument")?.optString("key") ?: "C"
    val drills = j.getJSONArray("drills").objects().filter { it.getJSONObject("track").getJSONArray("notes").length() > 0 }.map {
        Drill(it.getString("title"), it.optString("instructions"), it.optString("notation").ifEmpty { it.optString("tabs") }, it.getDouble("tempo_bpm"), it.getJSONObject("track"), song)
    }
}

/** The lessons on this phone, newest first. */
class Lessons(private val folder: File) {
    val all = mutableStateListOf<Lesson>()

    init {
        folder.mkdirs()
        all += folder.listFiles { f -> f.name.endsWith(".json") }!!.mapNotNull { f ->
            try { Lesson(f.nameWithoutExtension, JSONObject(f.readText())) } catch (e: JSONException) { Log.w("F0Craft", "unreadable ${f.name}", e); null }
        }.sortedByDescending { it.at }
    }
    /** Off the main thread; [show] it on that. */
    fun save(j: JSONObject): Lesson {
        val id = java.util.UUID.fromString(j.getString("lesson_id")).toString()
        return Lesson(id, j).also { File(folder, "$id.json").writeWhole(j.toString().toByteArray()) }
    }
    fun show(l: Lesson) { if (all.none { it.id == l.id }) { all.add(l); all.sortByDescending { it.at } } }
    fun of(song: String) = all.filter { it.song == song }
    fun drill(id: String) = all.firstNotNullOfOrNull { l -> l.drills.find { it.id == id } }
    fun delete(song: String) { for (l in of(song)) { File(folder, "${l.id}.json").delete(); all.remove(l) } }
}

/** The level that exercises are written at, 1 to 5, after these scores, oldest first: as core/progress.py has it. And how it moves next. */
fun level(scores: List<Double>): Pair<Int, String> {
    var level = 2; var ups = 0; var downs = 0
    for (s in scores) {
        ups = if (s >= 85) ups + 1 else 0
        downs = if (s < 50) downs + 1 else 0
        if (ups == 3) { level = (level + 1).coerceAtMost(5); ups = 0 }
        if (downs == 3) { level = (level - 1).coerceAtLeast(1); downs = 0 }
    }
    return level to listOfNotNull(if (level < 5) "${3 - ups} more ${if (ups == 2) "take" else "takes"} in a row at 85 or above for level ${level + 1}." else null,
        if (level > 1) "Three in a row under 50 move it down." else null).joinToString(" ")
}
