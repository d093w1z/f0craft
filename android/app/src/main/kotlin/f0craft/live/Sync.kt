package f0craft.live

import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.time.Instant
import java.util.UUID

/** A song that is on the server only, or on its way there. [percent] of its analysis; null: it hasn't begun. */
class Coming(val title: String, val percent: Int?)
class Elsewhere(val id: String, val title: String)

/**
 * Songs and takes, the same on the phone and the server. Takes never change, so they are only added; a
 * song that was corrected on the desktop is fetched again. Nothing is ever deleted on the other side,
 * and what was deleted there isn't sent again.
 * [outbox]: recordings to be analysed, each in a folder of its own. [main] runs something on the main thread.
 */
class Sync(private val songs: Songs, private val takes: Takes, private val lessons: Lessons, private val outbox: File, private val main: (() -> Unit) -> Unit) {
    class Result(val coming: List<Coming>, val elsewhere: List<Elsewhere>, val failed: String?, val recordingsWait: Boolean)

    private val jobs = mutableMapOf<String, String>()    // sent for analysis since the app started: job to file name
    private val refused = mutableSetOf<String>()         // takes and songs the server won't have: not asked again until the app starts anew

    fun send(name: String, from: java.io.InputStream) {
        val d = File(outbox, UUID.randomUUID().toString()).apply { mkdirs() }
        val f = File(d, name.replace('/', '_').takeLast(120).ifEmpty { "Recording" })
        val part = File(outbox, d.name + ".part")
        try { part.outputStream().use { from.copyTo(it); it.fd.sync() }; if (!part.renameTo(f)) throw IOException("can't write") }
        catch (e: IOException) { part.delete(); d.delete(); throw e }
    }
    fun waiting(): List<File> = outbox.listFiles { f -> f.isDirectory }?.sortedBy { it.lastModified() }?.mapNotNull { it.listFiles()?.firstOrNull() } ?: emptyList()

    /** Off the main thread. [removed]: what was deleted on this phone, and stays so. [recordings]: fetch sound now, or wait for Wi-Fi. */
    fun run(server: Server, removed: Set<String>, recordings: Boolean, step: () -> Unit = {}): Result {
        var failed: String? = null
        val there = server.get("/sync")
        val theirs = there.getJSONArray("songs").objects().associateBy { it.getString("song_id") }
        val takesThere = there.getJSONArray("takes").let { a -> List(a.length()) { a.getString(it) } }.toSet()
        val gone = there.optJSONArray("removed")?.let { a -> List(a.length()) { a.getString(it) } }?.toSet() ?: emptySet()

        for (s in songs.all.toList()) if (s.id !in theirs && s.id !in gone && s.id !in refused) {
            step()
            try { server.import(songs.file(s), "${s.id}.f0c") } catch (e: Refused) { refused += s.id; failed = "${s.title} could not be sent: ${e.message}" }
        }
        for (f in waiting()) {
            step()
            try { server.import(f, f.name).optString("job_id").let { if (it.isNotEmpty()) jobs[it] = f.name } }
            catch (e: Refused) { failed = "${f.name} could not be analysed: ${e.message}" }
            f.delete(); f.parentFile!!.delete()
        }
        for (t in takes.all.toList()) if (t.song.isNotEmpty() && t.score != null && t.id !in takesThere && t.id !in gone && t.song !in gone && t.id !in refused) {
            step()
            val body = takes.forServer(t) ?: continue
            try { server.post("/sessions", body) } catch (e: Refused) { if (e.status < 500) refused += t.id }  // it stays on the phone
        }

        // Songs before takes, which name them; their recordings last, as they are large.
        for ((id, s) in theirs) if (id !in removed && songs.all.none { it.id == id && it.rev == s.getString("revision") }) {
            step()
            val item = songs.save(server.get("/songs/$id?takes=false"), s.getString("revision"))
            main { songs.show(item) }
        }
        for (id in takesThere) if (id !in removed && takes.all.none { it.id == id }) {
            step()
            val r = server.get("/sessions/$id/report")
            val song = r.getString("song_id")
            val t = takes.received(r, theirs[song]?.getString("title") ?: "Song")
            main { takes.show(t) }
        }
        for (l in there.optJSONArray("lessons")?.objects() ?: emptyList()) if (l.getString("song_id") !in removed && lessons.all.none { it.id == l.getString("lesson_id") }) {
            step()
            val lesson = lessons.save(server.get("/lessons/${l.getString("lesson_id")}"))
            main { lessons.show(lesson) }
        }
        var wait = false
        for ((id, s) in theirs) if (s.getBoolean("recording") && id !in removed && !songs.recording(id).exists()) {
            if (!recordings) { wait = true; continue }
            try { server.fetch("/songs/$id/audio?wav=true", songs.recording(id), step) } catch (e: Refused) { failed = "The recording of ${s.getString("title")} could not be fetched: ${e.message}" }
        }

        // What is being analysed, whoever sent it; and what became of those this phone sent.
        val active = server.get("/sync").getJSONArray("jobs").objects()
        for ((id, name) in jobs.toMap()) if (active.none { it.getString("job_id") == id }) {
            val j = server.get("/jobs/$id")
            if (j.getString("state") == "failed") failed = "$name could not be analysed: ${j.optString("error")}"
            jobs -= id
        }
        return Result(active.map { Coming(it.getString("filename"), it.real("progress")?.let { p -> (p * 100).toInt() } ?: 0) },
            theirs.values.filter { it.getString("song_id") in removed }.map { Elsewhere(it.getString("song_id"), it.getString("title")) }, failed, wait)
    }
}

/** A take as the server takes it (api/main.py, SessionIn). [m]: what the engine handed in. */
internal fun sessionOf(m: JSONObject, at: Long): JSONObject? {
    val tag = m.optJSONObject("tag") ?: return null
    val kind = m.getJSONObject("instrument").getString("kind")
    val heard = m.getJSONObject("takes").optJSONObject(if (kind == Kind.KEYBOARD.id) "midi" else "audio") ?: return null
    val jam = m.getJSONObject("jam")
    return JSONObject().put("take_id", m.getString("take_id")).put("song_id", tag.getString("song_id")).put("reference_track_id", tag.getString("track_id"))
        .put("instrument", when (kind) { Kind.KEYBOARD.id -> "midi"; Kind.CHORDS.id -> "chords"; else -> "audio" }).put("user_take", heard)
        .put("loop_start_sec", jam.getDouble("loop_start_sec")).put("loop_end_sec", jam.getDouble("loop_end_sec")).put("end_sec", jam.getDouble("end_sec"))
        .put("playback_rate", jam.getDouble("playback_rate")).put("transpose", tag.optInt("steps") + if (kind == Kind.CHORDS.id) 0 else 12 * tag.optInt("octave"))
        .put("played_at", Instant.ofEpochMilli(at).toString())
        .put("telemetry", JSONObject().put("instrument", m.getJSONObject("instrument")).put("how", tag.optString("how")).put("calibrated", m.opt("calibrated")).put("compensation_ms", m.opt("compensation_ms")).put("device", "phone"))
}
