package f0craft.live

import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.File
import java.nio.file.Files
import java.util.UUID

/** The phone's side of experiments/16-phone-sync, which starts the server this talks to and looks at what it has afterwards. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class SyncTest {
    private val address = System.getenv("F0CRAFT_TEST_SERVER") ?: ""
    private val code = System.getenv("F0CRAFT_TEST_CODE") ?: ""

    private class Phone {
        val dir: File = Files.createTempDirectory("phone").toFile()
        val songs = Songs(File(dir, "songs"))
        val takes = Takes(File(dir, "takes"))
        val lessons = Lessons(File(dir, "lessons"))
        val sync = Sync(songs, takes, lessons, File(dir, "outbox")) { it() }
        val removed = mutableSetOf<String>()
        fun run(s: Server, recordings: Boolean = true) = sync.run(s, removed, recordings)
    }

    /** What the engine hands in after a song: every note [late] seconds late. */
    private fun Phone.play(song: Song, steps: Int, late: Double, how: String = "Melody, Guitar"): String {
        val id = UUID.randomUUID().toString()
        val sound = File(dir, "$id.wav").apply { writeBytes(ByteArray(44 + 96000)) }
        val part = song.parts[0].moved(steps)
        val notes = JSONArray().also { a -> for (n in part.notes) a.put(JSONObject().put("note_id", n.id).put("pitch_midi", n.pitch).put("cents_offset", 3.0).put("start_sec", n.start + late).put("duration_sec", n.dur)
            .put("velocity", JSONObject.NULL).put("confidence", 0.9).put("source", "mic_yinfft")) }
        val m = JSONObject().put("type", "session_take").put("take_id", id).put("sound_path", sound.path).put("calibrated", true).put("compensation_ms", JSONObject().put("audio", 64.6))
            .put("instrument", JSONObject().put("kind", "guitar").put("key", "C")).put("tag", JSONObject().put("kind", "song").put("song_id", song.item.id).put("track_id", part.id).put("title", song.item.title)
                .put("steps", if (steps == 0) 0 else steps - 12).put("octave", if (steps == 0) 0 else 1).put("how", how))
            .put("takes", JSONObject().put("audio", JSONObject().put("track_id", "x").put("role", "user_take").put("instrument", "guitar").put("provenance", "live_capture").put("algorithm", "mic_yinfft").put("notes", notes)))
            .put("jam", JSONObject().put("loop_start_sec", 0.0).put("loop_end_sec", song.end).put("end_sec", song.end).put("playback_rate", 1.0))
        assertTrue(takes.save(m))
        takes.addReport(id, JSONObject().put("instrument", "audio").put("notes", JSONArray()).put("summary", JSONObject().put("composite_score", 90).put("matched", 1).put("reference_notes", 1).put("missed", 0).put("extra", 0).put("timing_ms", JSONObject())))
        return id
    }

    @Test fun addressAndCode() {
        val c = "abcd-efgh-ijkl-mnop-qrst-uvwx-yz23-4567"
        Server.of(" https://Box.local:8443/ ", c.uppercase() + "\n").let { assertEquals(listOf("Box.local", 8443, c.replace("-", "")), listOf(it.host, it.port, it.code)) }
        assertEquals(8000, Server.of("10.0.0.2", c).port)
        for ((a, k) in listOf("" to c, "a b" to c, "a/b" to c, "a:x" to c, "a:99999" to c, "a" to c.dropLast(1), "a" to c.replace('a', '1'))) assertThrows(Unreadable::class.java) { Server.of(a, k) }
    }

    /** The same cases as in core/progress.py. */
    @Test fun levels() {
        fun l(vararg runs: Pair<Int, Int>) = level(runs.flatMap { (score, times) -> List(times) { score.toDouble() } }).first
        assertEquals(listOf(2, 3, 2, 4, 5, 1, 1, 2), listOf(l(), l(90 to 3), l(90 to 2, 80 to 1, 90 to 2), l(90 to 6), l(90 to 30), l(40 to 3), l(40 to 9), l(90 to 3, 40 to 3)))
        assertEquals("1 more take in a row at 85 or above for level 3. Three in a row under 50 move it down.", level(listOf(90.0, 90.0)).second)
        assertEquals(2, level(listOf(84.9, 85.0, 85.0)).first)
    }

    @Test fun recordings() {
        assertTrue(isRecording("x.MP3", null)); assertTrue(isRecording("voice note", "audio/ogg")); assertTrue(!isRecording("x.mid", "audio/midi")); assertTrue(!isRecording("x.mid", "audio/*")); assertTrue(!isRecording("x.mxl", "application/octet-stream"))
        assertEquals(".ogg", ending("audio/ogg")); assertEquals(".mp3", ending("audio/mpeg"))
    }

    /** A song whose notes nobody found, and no beats either. */
    @Test fun chordsOnly() {
        val chords = JSONArray().put(JSONObject().put("chord_id", "c1").put("symbol", "Bb").put("root", "Bb").put("bass", JSONObject.NULL).put("start_sec", 0.5).put("end_sec", 2.0))
        val s = Song(SongItem("1", "x", "", 3, 0), JSONObject().put("metadata", JSONObject().put("duration_sec", 3)).put("global_analysis", JSONObject())
            .put("tracks", JSONArray().put(JSONObject().put("track_id", "full_mix_analysis").put("role", "chords").put("instrument", "full_mix").put("notes", JSONArray()).put("beats", JSONArray().put(JSONObject().put("is_downbeat", false))).put("chords", chords))))
        assertTrue(s.chordsOnly); assertEquals(58, s.parts[0].notes[0].pitch); assertEquals(60, s.parts[0].moved(2).json.getJSONArray("notes").getJSONObject(0).getInt("pitch_midi")); assertEquals(1, s.bars.size)
    }

    @Test fun withTheServer() {
        assumeTrue("run by experiments/16-phone-sync", address.isNotEmpty())
        val server = Server.of(address, code)
        val desktop = JSONObject(System.getenv("F0CRAFT_TEST_DESKTOP")!!)  // a song and a take made there

        // Only the server the code is from gets the password, and only the right password gets in.
        val k = server.code
        fun other(i: Int) = k.replaceRange(i, i + 1, if (k[i] == 'a') "b" else "a")
        assertTrue(assertThrows(Away::class.java) { Server(server.host, server.port, other(0)).get("/sync") }.message!!.contains("isn't the server"))
        assertEquals(Server.NOT_ACCEPTED, assertThrows(Away::class.java) { Server(server.host, server.port, other(31)).get("/sync") }.message)
        assertTrue(assertThrows(Away::class.java) { Server(server.host, 1, k).get("/sync") }.message!!.contains("isn't answering"))

        // A song and a take from the phone; the desktop's come back.
        val a = Phone()
        val ode = File("src/main/assets/ode-to-joy.musicxml").readBytes()
        val item = a.songs.save(importSong(ode, "Ode to Joy")).also { a.songs.show(it) }
        val mine = a.play(a.songs.open(item), 14, 0.02)
        assertTrue(assertThrows(Away::class.java) { a.run(Server(server.host, 1, k)) }.message!!.isNotEmpty())  // made while the server was away
        a.run(server)
        assertEquals(setOf(item.id, desktop.getString("song")), a.songs.all.map { it.id }.toSet())
        assertEquals(setOf(mine, desktop.getString("take")), a.takes.all.map { it.id }.toSet())
        val theirs = a.takes.all.first { it.id == desktop.getString("take") }
        assertTrue(!theirs.sound.exists() && a.takes.report(theirs)!!.score == theirs.score && theirs.title == "Desktop song")
        assertTrue(a.songs.open(a.songs.all.first { it.id == desktop.getString("song") }).parts.isNotEmpty())

        // Again and again: nothing twice. Another phone gets all of it, with the score the server gave.
        a.run(server); a.run(server)
        assertEquals(2, a.songs.all.size); assertEquals(2, a.takes.all.size)
        val b = Phone()
        b.songs.show(b.songs.save(importSong(ode, "Ode to Joy")))  // the same file, added there too
        b.run(server)
        assertEquals(a.songs.all.map { it.id }.toSet(), b.songs.all.map { it.id }.toSet()); assertEquals(2, b.takes.all.size)
        b.takes.all.first { it.id == mine }.let { t -> assertEquals("Melody, Guitar" to Kind.GUITAR, t.how to t.kind); assertTrue("score ${t.score}: ${b.takes.report(t)!!.matched} of ${b.takes.report(t)!!.expected}, ${b.takes.report(t)!!.lateMs} ms", t.score!! > 90) }  // in another key and octave, and late by 20 ms
        assertTrue(Phone().also { it.run(server) }.takes.all.map { it.at }.zipWithNext().all { (x, y) -> x >= y })

        // Exercises from the take as it was played, 14 half steps up. They come to the other phone too, and playing one isn't progress in the song.
        val made = server.post("/tutor/lesson", JSONObject().put("session_id", mine).put("instrument", "guitar").put("key", "C")).getString("lesson_id")
        a.run(server); b.run(server)
        val lesson = a.lessons.of(item.id).single()
        assertEquals(made to Kind.GUITAR, lesson.id to lesson.kind); assertEquals("Slowly.", lesson.drills[0].instructions)
        assertEquals(lesson.drills[0].id, Lessons(File(b.dir, "lessons")).of(item.id).single().drills[0].id)  // also after the app was closed
        val drill = lesson.drills[0].song()
        val higher = a.songs.open(item).parts[0].moved(14).notes.map { it.pitch }
        assertTrue(drill.parts.single().notes.map { it.pitch }.let { p -> p.size >= 4 && higher.windowed(p.size).any { it == p } })
        assertEquals(2, a.songs.all.size)
        val tried = a.play(drill, 0, 0.0, "Exercise, Guitar")
        a.run(server); b.run(server)
        b.takes.all.first { it.id == tried }.let { assertTrue(it.drill && it.score!! > 90 && it.song == item.id && it.how == "Exercise, Guitar") }
        assertEquals(listOf(mine), b.takes.all.filter { it.song == item.id && !it.drill }.map { it.id })
        assertTrue(Takes(File(a.dir, "takes")).all.first { it.id == tried }.drill)

        // Deleted here: it stays away from here, and stays there.
        b.songs.delete(item); b.removed += item.id
        assertEquals(listOf(item.id), b.run(server).elsewhere.map { it.id }); assertEquals(1, b.songs.all.size)

        // Deleted on the desktop: this phone keeps it, and doesn't bring it back there (the gate counts).
        val c = Phone()
        c.songs.show(c.songs.save(desktop.getJSONObject("removed")))
        assertEquals(null, c.run(server).failed); assertEquals(3, c.songs.all.size)

        // A recording shared to the phone is analysed on the server and can then be played without it.
        File(System.getenv("F0CRAFT_TEST_WAV")!!).inputStream().use { a.sync.send("My tune \"live\".wav", it) }
        assertEquals(1, a.sync.waiting().size)
        val until = System.currentTimeMillis() + 300_000
        var seen = 0
        while (a.songs.all.size < 3) {
            assertTrue("not analysed in time", System.currentTimeMillis() < until)
            a.run(server, false).let { assertEquals(null, it.failed); seen += it.coming.size }
            Thread.sleep(500)
        }
        assertTrue(seen > 0); assertEquals(0, a.sync.waiting().size)
        val tune = a.songs.all.first { it.id != item.id && it.id != desktop.getString("song") }
        assertTrue(a.songs.open(tune).recording == null && a.run(server, false).recordingsWait)
        assertThrows(IllegalStateException::class.java) { a.sync.run(server, emptySet(), true) { error("playing") } }
        assertTrue(a.dir.walk().none { it.name.endsWith(".part") })
        a.run(server)
        val s = a.songs.open(tune)
        assertTrue(s.chords.isNotEmpty() && s.parts.isNotEmpty() && s.recording!!.length() > 48000 * 4 * 10)

        // One that can't be read is told, once, and doesn't come back.
        a.sync.send("broken.mp3", "not music".byteInputStream())
        var failed = a.run(server).failed
        while (failed == null && System.currentTimeMillis() < until) { Thread.sleep(300); failed = a.run(server).failed }
        assertTrue(failed!!, "broken.mp3" in failed); assertEquals(null, a.run(server).failed)
    }
}
