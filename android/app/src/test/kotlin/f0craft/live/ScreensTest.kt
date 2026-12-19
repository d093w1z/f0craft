package f0craft.live

import android.graphics.Bitmap
import android.graphics.Canvas
import android.view.View
import androidx.activity.ComponentActivity
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.test.junit4.createAndroidComposeRule
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import java.io.File
import kotlin.math.sin

/** Draws every screen as a phone would, into build/screens, with a pretend engine behind it. */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [35])
class ScreensTest {
    @get:Rule val rule = createAndroidComposeRule<ComponentActivity>()

    private fun phone(size: String, fontScale: Float) {
        RuntimeEnvironment.setQualifiers(size)
        RuntimeEnvironment.setFontScale(fontScale)
    }

    private fun draw(name: String, live: Live, screen: @Composable () -> Unit) {
        rule.setContent { F0CraftTheme(live.highContrast) { Box(Modifier.fillMaxSize().background(LocalColours.current.app)) { screen() } } }
        rule.waitForIdle()
        val f = File("build/screens/$name.png").apply { parentFile!!.mkdirs() }
        val view = rule.activity.findViewById<View>(android.R.id.content)
        val b = Bitmap.createBitmap(view.width, view.height, Bitmap.Config.ARGB_8888)
        rule.runOnUiThread { view.draw(Canvas(b)) }
        f.outputStream().use { b.compress(Bitmap.CompressFormat.PNG, 100, it) }
    }

    private fun live(kind: Kind = Kind.GUITAR) = Live(RuntimeEnvironment.getApplication()).also { it.kind = kind; it.running = true }
    private fun song() = importSong(File("src/main/assets/ode-to-joy.musicxml").readBytes(), "x").let { Song(SongItem("1", "Ode to Joy", "Ludwig van Beethoven", 38, 0), it) }

    /** Six seconds of telemetry. [midi] by song time: what is heard, or null. */
    private fun Live.play(kind: Kind, songEnd: Double?, seconds: Double = 6.0, midi: (Double) -> Double?) {
        for (i in 0..(seconds * 60).toInt()) {
            val t = (songEnd ?: seconds) - seconds + i / 60.0
            val at = ((t + 10) * 48000).toLong()
            val m = midi(t)
            val harp = if (kind == Kind.HARMONICA && m != null) harpSpot(Math.round(m).toInt(), "C") else null
            heard(JSONObject().put("type", "telemetry").put("sample_clock", at).put("song_time_sec", songEnd?.let { t } ?: JSONObject.NULL).put("transport_state", if (songEnd != null) "playing" else "stopped")
                .put("jam", if (songEnd == null) JSONObject.NULL else JSONObject().put("elapsed_sec", t).put("bpm", 100).put("playback_rate", 1).put("region_start_sec", 0).put("tag", JSONObject().put("kind", "song")))
                .put("audio_input", JSONObject().put("rms_db", if (m == null) -70 else -20).put("sample_index", at).put("pitched", m != null).put("settled", true)
                    .put("midi_float", m ?: JSONObject.NULL).put("cents_offset", m?.let { (it - Math.round(it)) * 100 } ?: JSONObject.NULL).put("aligned_song_time_sec", songEnd?.let { t } ?: JSONObject.NULL)
                    .put("harmonica", harp?.let { JSONObject().put("hole", it.hole).put("breath", if (it.draw) "draw" else "blow").put("bend_semitones", it.bend).put("ambiguous", false).put("state", "stable") } ?: JSONObject.NULL))
                .put("active_midi_notes", JSONArray()).put("chord", JSONObject.NULL).put("audio_links", JSONObject().put("mic_port", "mic 1").put("output_port", "out 2"))
                .put("calibration", JSONObject().put("state", "done").put("source", "stored").put("round_trip_ms", 64.6).put("round_trip_samples", 3100).put("spread_ms", 0.2)))
        }
    }
    private fun melody(part: SongPart) = { t: Double -> part.notes.find { t >= it.start + 0.03 && t < it.start + it.dur - 0.05 }?.let { it.pitch + 0.08 * sin(t * 30) } }

    private fun song(name: String, kind: Kind, playing: Boolean, contrast: Boolean = false, until: Double = 5.1) {
        val live = live(kind).also { it.highContrast = contrast }
        val s = song()
        live.practice = Practice(s, kind)
        live.speaker = !playing
        // The fifth note a tone flat, the sixth left out: how wrong and missed look.
        if (playing) live.play(kind, until, until) { t -> melody(live.mine!!)(t)?.let { if (t > 2.4 && t < 3.0) it - 2 else if (t > 3.0 && t < 3.6) null else it } }
        if (playing && kind == Kind.GUITAR) s.parts[0].notes.filter { it.start + 0.2 < until }.forEachIndexed { i, n -> assertEquals("note $i", i !in 4..5, n.id in live.hits) }
        draw(name, live) { SongScreen(live, live.practice!!) {} }
    }

    @Test fun songGuitar() { phone(MINE, 1.35f); song("song-guitar", Kind.GUITAR, true) }
    @Test fun songHarmonica() { phone(MINE, 1.35f); song("song-harmonica", Kind.HARMONICA, true) }
    @Test fun songVoice() { phone(MINE, 1.35f); song("song-voice", Kind.VOICE, true) }
    @Test fun songContrast() { phone(MINE, 1.35f); song("song-contrast", Kind.GUITAR, true, true) }
    @Test fun songWide() { phone(WIDE, 1.35f); song("song-wide", Kind.GUITAR, true) }
    @Test fun songMistakes() { phone(MINE, 1.35f); song("song-mistakes", Kind.GUITAR, true, until = 3.7) }
    @Test fun songLargest() { phone(MINE, 2f); song("song-largest", Kind.HARMONICA, true) }
    @Test fun songSmallPhone() { phone("w360dp-h592dp-xhdpi", 1f); song("song-small", Kind.HARMONICA, true) }
    @Test fun songChords() { phone(MINE, 1.35f); song("song-chords", Kind.CHORDS, true) }
    @Test fun settingsLargest() { phone(MINE, 2f); song("settings-largest", Kind.HARMONICA, false) }
    @Test fun songBass() {
        phone(MINE, 1.35f)
        val l = live(Kind.HARMONICA)
        val p = Practice(song(), Kind.HARMONICA).also { it.part = it.song.parts[1]; it.steps = 2 }
        l.practice = p
        val was = p.part.notes
        assertEquals(0, unplayable(l.mine!!.notes.map { it.pitch }, Kind.HARMONICA, "C"))
        assertEquals(was.map { it.pitch + 2 + 12 * l.octave }, l.mine!!.json.getJSONArray("notes").objects().map { it.getInt("pitch_midi") })  // what is scored
        l.play(Kind.HARMONICA, 5.1, 5.1) { t -> l.mine!!.notes.find { t >= it.start && t < it.start + it.dur }?.pitch?.toDouble() }
        assertEquals(true, was[0].id in l.hits)
        draw("song-bass", l) { SongScreen(l, p) {} }
    }
    @Test fun songSettings() {
        phone("w423dp-h2100dp-408dpi", 1.35f)
        val l = live(Kind.HARMONICA)
        l.practice = Practice(song(), Kind.HARMONICA).also { it.part = it.song.parts[1]; it.steps = 1 }
        l.takes.all.addAll(listOf(74 to "Melody, Harmonica", 61 to "Melody, Harmonica, 75 % speed, bars 1 to 8").map { (score, how) ->
            Take("$score", 1797515488055, Kind.HARMONICA, "C", 38, 60, "Ode to Joy", score, File("x"), "1", how) })
        draw("song-settings", l) { SongScreen(l, l.practice!!) {} }
    }
    private fun lesson(): Lesson {
        val notes = JSONArray(); var at = 0.0
        for ((i, p) in listOf(64, 64, 65, 67, 67, 65).withIndex()) { notes.put(JSONObject().put("note_id", "d$i").put("pitch_midi", p).put("cents_offset", 0).put("start_sec", at).put("duration_sec", 0.86).put("confidence", 1).put("source", "x")); at += 0.86 }
        fun drill(n: Int, title: String) = JSONObject().put("title", title).put("instructions", "Play slowly and hold each note until the next one begins.").put("notation", "1:0 1:0 1:1 1:3 1:3 1:1").put("tempo_bpm", 70)
            .put("track", JSONObject().put("track_id", "drill_x_$n").put("role", "melody").put("instrument", "guitar").put("notes", notes))
        return Lesson("l", JSONObject().put("song_id", "1").put("created_at", "2026-12-19T10:00:00+00:00").put("feedback", "You played 55 of 62 notes. Most of the missed ones are where the tune goes up in bar 2.")
            .put("instrument", JSONObject().put("kind", "guitar").put("key", "C")).put("drills", JSONArray().put(drill(1, "Up to the G")).put(drill(2, "Back down, evenly"))))
    }
    private fun practised(): Live {
        RuntimeEnvironment.getApplication().getSharedPreferences("settings", 0).edit().putString("server host", "homelab").putString("server code", "a".repeat(32)).commit()
        val l = live()
        l.lessons.show(lesson())
        l.takes.all.addAll(listOf(91.2, 88.0, 74.4, 61.0, 66.6, 43.0, 38.2).mapIndexed { i, s -> Take("$i", 1797515488055 - i * 86_400_000L, Kind.GUITAR, "C", 38, 60, "Ode to Joy", Math.rint(s).toInt(), File("x"), "1", "Melody, Guitar", "P1", s) })
        l.takes.all.add(Take("d", 1797515488055, Kind.GUITAR, "C", 5, 6, "Up to the G", 83, File("x"), "1", "Exercise, Guitar", "drill_x_1", 83.1))
        l.practice = Practice(song(), Kind.GUITAR)
        return l
    }
    @Test fun songProgress() { phone("w423dp-h2700dp-408dpi", 1.35f); val l = practised(); draw("song-progress", l) { SongScreen(l, l.practice!!) {} } }
    @Test fun drill() {
        phone("w423dp-h1900dp-408dpi", 1.35f)
        val l = practised()
        val song = l.practice!!
        l.practise(l.lessons.all[0].let { it.drills[0] }, l.lessons.all[0], song)
        assertEquals(listOf(64, 64, 65, 67, 67, 65), l.mine!!.notes.map { it.pitch }); assertEquals(song, l.practice!!.parent)
        draw("drill", l) { SongScreen(l, l.practice!!) {} }
    }
    @Test fun songCountIn() {
        phone(MINE, 1.35f)
        val l = live(Kind.GUITAR)
        l.practice = Practice(song(), Kind.GUITAR)
        // Half speed, one song second (two real ones) before the start: 50 clicks a minute make two.
        l.heard(JSONObject().put("type", "telemetry").put("sample_clock", 48000).put("song_time_sec", JSONObject.NULL).put("transport_state", "count_in")
            .put("jam", JSONObject().put("elapsed_sec", -1.0).put("bpm", 50).put("playback_rate", 0.5).put("region_start_sec", 0).put("tag", JSONObject().put("kind", "song")))
            .put("audio_input", JSONObject().put("rms_db", -70).put("sample_index", 48000).put("pitched", false).put("settled", false).put("midi_float", JSONObject.NULL).put("cents_offset", JSONObject.NULL)
                .put("aligned_song_time_sec", JSONObject.NULL).put("harmonica", JSONObject.NULL))
            .put("active_midi_notes", JSONArray()).put("chord", JSONObject.NULL).put("audio_links", JSONObject().put("mic_port", "mic 1").put("output_port", "out 2"))
            .put("calibration", JSONObject().put("state", "done").put("source", "stored").put("round_trip_ms", 64.6).put("round_trip_samples", 3100).put("spread_ms", 0.2)))
        assertEquals(2, l.countIn)
        draw("song-countin", l) { SongScreen(l, l.practice!!) {} }
    }
    @Test fun songStopped() { phone(MINE, 1.35f); song("song-stopped", Kind.GUITAR, false) }
    @Test fun songs() { phone(MINE, 1.35f); val l = live(); l.songs.show(song().item); draw("songs", l) { SongsScreen(l) } }
    @Test fun play() { phone(MINE, 1.35f); val l = live(); l.play(Kind.GUITAR, null) { 52 + 0.1 * sin(it * 20) }; draw("play", l) { PlayScreen(l) } }
    @Test fun playHarmonica() { phone(MINE, 1.35f); val l = live(Kind.HARMONICA); l.play(Kind.HARMONICA, null) { 69 + 0.15 }; draw("play-harmonica", l) { PlayScreen(l) } }
    @Test fun playWide() { phone(WIDE, 1.35f); val l = live(Kind.HARMONICA); l.play(Kind.HARMONICA, null) { 69 + 0.15 }; draw("play-wide", l) { PlayScreen(l) } }
    @Test fun tools() { phone(MINE, 1.35f); val l = live(); draw("tools", l) { ToolsScreen(l) } }
    @Test fun metronome() { phone(MINE, 1.35f); val l = live(); draw("metronome", l) { MetronomeScreen(l) } }
    @Test fun setup() { phone(MINE, 1.35f); val l = live(); l.play(Kind.GUITAR, null) { null }; draw("setup", l) { SetupScreen(l) } }
    @Test fun welcome() { phone(MINE, 1.35f); val l = live(); draw("welcome", l) { Welcome(l) } }
    @Test fun welcomeLargest() { phone("w360dp-h592dp-xhdpi", 2f); val l = live(); draw("welcome-largest", l) { Welcome(l) } }
    @Test fun setupWhole() { phone("w423dp-h1900dp-408dpi", 1.35f); val l = live(); l.away = "The server 192.168.1.20 isn't answering."; l.play(Kind.GUITAR, null) { null }; draw("setup-whole", l) { SetupScreen(l) } }
    @Test fun setupConnected() {
        phone("w423dp-h1900dp-408dpi", 1.35f)
        RuntimeEnvironment.getApplication().getSharedPreferences("settings", 0).edit().putString("server host", "homelab").putString("server code", "a".repeat(32)).commit()
        val l = live(); l.play(Kind.GUITAR, null) { null }
        l.songs.show(song().item)
        l.coming = listOf(Coming("Voice note.ogg", null), Coming("Autumn Leaves.mp3", 40)); l.elsewhere = listOf(Elsewhere("2", "Blue Bossa")); l.away = "The server homelab isn't answering."
        draw("setup-connected", l) { androidx.compose.foundation.layout.Column { Box(Modifier.weight(0.4f)) { SongsScreen(l) }; Box(Modifier.weight(0.6f)) { SetupScreen(l) } } }
    }
    @Test fun report() {
        phone(MINE, 1.35f)
        val notes = JSONArray()
        for (i in 0 until 62) notes.put(JSONObject().put("ref_note_id", "n_$i").put("status", if (i % 9 == 4) "missed" else "matched").put("timing_offset_ms", listOf(5, -60, 12, 70)[i % 4]))
        val r = Report(JSONObject().put("instrument", "audio").put("notes", notes).put("summary", JSONObject().put("composite_score", 81.6).put("matched", 55).put("reference_notes", 62).put("missed", 7)
            .put("extra", 3).put("timing_ms", JSONObject().put("mean", 22.4)).put("intonation", JSONObject().put("steady_rms_cents", 14.2))))
        val l = live()
        draw("report", l) { ReportView(r) }
    }

    private companion object {
        const val MINE = "w423dp-h820dp-408dpi"  // between the bars of the phone it is tested on, 1080 x 2376
        const val WIDE = "w880dp-h340dp-land-408dpi"
    }
}
