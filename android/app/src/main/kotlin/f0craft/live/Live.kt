package f0craft.live

import android.Manifest.permission.RECORD_AUDIO
import android.content.Context
import android.content.pm.PackageManager
import android.media.AudioAttributes
import android.media.AudioDeviceInfo
import android.media.AudioFocusRequest
import android.media.AudioManager
import android.media.midi.MidiDeviceInfo
import android.media.midi.MidiManager
import android.os.Handler
import android.os.Looper
import android.net.ConnectivityManager
import android.net.Uri
import android.os.SystemClock
import android.provider.OpenableColumns
import android.util.Log
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException
import kotlin.concurrent.thread
import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.roundToInt

private val RECORDINGS = mapOf("wav" to "audio/x-wav", "flac" to "audio/flac", "mp3" to "audio/mpeg", "ogg" to "audio/ogg", "m4a" to "audio/mp4", "aac" to "audio/aac", "opus" to "audio/opus")  // what api/main.py takes
internal fun isRecording(name: String, type: String?) = name.substringAfterLast('.', "").lowercase() in RECORDINGS ||
    type != null && type.startsWith("audio/") && "mid" !in type && name.substringAfterLast('.', "").lowercase() !in setOf("mid", "midi", "kar")
internal fun ending(type: String?) = "." + (RECORDINGS.entries.find { it.value == type }?.key ?: if (type?.contains("wav") == true) "wav" else if (type?.contains("flac") == true) "flac" else "mp3")  // ffmpeg looks inside anyway

class Harp(val hole: Int, val draw: Boolean, val bend: Int, val unsure: Boolean)

/** One pitch the mic heard. [settled]: the last few readings agree; the first ones of a note can be wrong. */
class Heard(val sample: Long, val midi: Double, val cents: Double, val settled: Boolean, val state: String, val harp: Harp?, val songTime: Double?)
class Chord(val symbol: String, val sure: Int, val other: String)
class Delay(val state: String, val source: String, val ms: Double, val samples: Long, val spreadMs: Double)

/**
 * The engine as the screens see it. Open only while the app is on screen: the microphone is never used
 * in the background, and closing hands in a take that is still running.
 */
class Live(private val app: Context) {
    private val audio = app.getSystemService(AudioManager::class.java)
    private val midi: MidiManager? = app.getSystemService(MidiManager::class.java)
    private val main = Handler(Looper.getMainLooper())
    private val settings = app.getSharedPreferences("settings", Context.MODE_PRIVATE)
    private val delays = app.getSharedPreferences("delays", Context.MODE_PRIVATE)  // "mic > output" to samples
    private var engine: Engine? = null

    // --- what the screens show ---
    var tab by mutableStateOf(Tab.PLAY)
    var running by mutableStateOf(false); internal set
    var problem by mutableStateOf<String?>(null); private set
    /** The note to show: goes on for a second after it ends, marked by [sounding]. */
    var heard by mutableStateOf<Heard?>(null); private set
    var sounding by mutableStateOf(false); private set
    /** For reading: the middle one of the last readings, a few times a second. */
    var steadyMidi by mutableStateOf<Double?>(null); private set
    var steadyCents by mutableStateOf(0.0); private set
    val trail = ArrayDeque<Heard?>()  // the last seconds, null where a note ended; drawn when [clock] changes
    var clock by mutableStateOf(0L); private set
    var levelDb by mutableStateOf(-120.0); private set
    var humHz by mutableStateOf(0); private set                // 50 or 60: the mains are most of what is heard
    var quietDb by mutableStateOf<Double?>(null); private set  // the quietest of the last three seconds
    var chord by mutableStateOf<Chord?>(null); private set
    var keys by mutableStateOf(emptyList<Int>()); private set
    var doing by mutableStateOf(""); private set   // METRONOME, TAKE, "hear" and a take's id, or nothing
    var elapsed by mutableStateOf(0.0); private set
    var beat by mutableStateOf(-1); private set  // beats since the metronome started, -1 while it is off
    var songTime by mutableStateOf<Double?>(null); private set  // where the song is, null while none plays
    var countingIn by mutableStateOf(false); private set
    var countIn by mutableStateOf(0); private set               // beats left before the song starts
    var report by mutableStateOf<Report?>(null)                 // of the take that has just ended
    var importing by mutableStateOf(false); private set
    // The player's own server, if they have one (Sync.kt).
    var server by mutableStateOf(settings.getString("server host", null)?.let { Server(it, settings.getInt("server port", 8000), settings.getString("server code", "")!!) }); private set
    var syncing by mutableStateOf(false); private set
    var away by mutableStateOf<String?>(null); internal set     // why the server can't be used now
    var connecting by mutableStateOf(false); private set
    var coming by mutableStateOf(emptyList<Coming>()); internal set
    var elsewhere by mutableStateOf(emptyList<Elsewhere>()); internal set
    var recordingsWait by mutableStateOf(false); private set    // for a connection that doesn't cost
    var welcomed by mutableStateOf(settings.getBoolean("welcomed", false)); private set
    var speaker by mutableStateOf(false); internal set          // sound comes from the phone itself
    val takes = Takes(File(app.filesDir, "library/takes"))
    val songs = Songs(File(app.filesDir, "library/songs"))
    var delay by mutableStateOf<Delay?>(null); private set
    var micName by mutableStateOf(""); private set
    var outputName by mutableStateOf(""); private set
    var bluetooth by mutableStateOf(false); private set
    val keyboards = mutableStateListOf<MidiDeviceInfo>()
    val lessons = Lessons(File(app.filesDir, "library/lessons"))
    private val sync = Sync(songs, takes, lessons, File(app.filesDir, "library/outbox")) { main.post(it) }

    // --- what the player chose ---
    private var kindNow by mutableStateOf(Kind.entries.find { it.id == settings.getString("kind", null) } ?: Kind.GUITAR)
    private var keyNow by mutableStateOf(settings.getString("key", "C")!!)
    private var a4Now by mutableStateOf(settings.getInt("a4", 440))
    private var contrastNow by mutableStateOf(settings.getBoolean("high contrast", false))
    var kind get() = kindNow; set(v) { kindNow = v; settings.edit().putString("kind", v.id).apply(); listen(v) }
    var key get() = keyNow; set(v) { keyNow = v; settings.edit().putString("key", v).apply(); listen(kind) }
    var a4 get() = a4Now; set(v) { a4Now = v.coerceIn(415, 466); settings.edit().putInt("a4", a4Now).apply(); listen(asked) }
    var highContrast get() = contrastNow; set(v) { contrastNow = v; settings.edit().putBoolean("high contrast", v).apply() }
    var bpm by mutableStateOf(settings.getInt("bpm", 100))
    var beats by mutableStateOf(settings.getInt("beats", 4))

    private var asked = kind
    private var wanted = ""          // the set_instrument that the engine has
    private val levels = ArrayDeque<Pair<Long, Double>>()
    private val recent = ArrayDeque<Heard>()
    private var steadyAt = 0L
    private var deviceIds = ""
    private var restored = ""        // the devices whose stored delay the engine was given

    val allowed get() = app.checkSelfPermission(RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED

    private val midiWatcher = object : MidiManager.DeviceCallback() {
        override fun onDeviceAdded(info: MidiDeviceInfo) = plugIn(info)
        override fun onDeviceRemoved(info: MidiDeviceInfo) { engine?.removeMidi(info.id); keyboards.removeAll { it.id == info.id } }
    }

    fun open() {
        if (engine != null || !allowed) return
        try {
            val waiting = File(app.filesDir, "takes").apply { mkdirs() }
            takes.adopt(waiting)
            engine = Engine(waiting.path, UNPROCESSED).apply { command("send_takes") }  // those that ended as the app was left
        } catch (e: IOException) {
            problem = "The microphone or speaker can't be used now (${e.message}). Another app may be using it."
            return
        }
        problem = null
        running = true
        wanted = ""; restored = ""; deviceIds = ""
        listen(asked)
        midi?.registerDeviceCallback(midiWatcher, main)
        @Suppress("DEPRECATION") midi?.devices?.forEach(::plugIn)
    }

    fun close() {
        midi?.unregisterDeviceCallback(midiWatcher)
        audio.abandonAudioFocusRequest(focus)
        engine?.close()
        engine = null
        running = false; beat = -1; doing = ""; songTime = null; heard = null; sounding = false; steadyMidi = null; keys = emptyList(); chord = null
        trail.clear(); recent.clear(); levels.clear(); keyboards.clear()
    }

    private fun plugIn(info: MidiDeviceInfo) {
        val into = engine
        if (info.outputPortCount == 0 || into == null || keyboards.any { it.id == info.id }) return
        keyboards += info
        midi?.openDevice(info, { device -> if (device != null && engine === into) into.addMidi(info.id, device) }, main)
    }

    /** Listen for this instrument; what is playing or recording stops, as the engine can't change during it. */
    fun listen(to: Kind) {
        asked = to
        val e = engine ?: return
        val p = JSONObject().put("kind", to.id).put("key", key).put("a4", a4)
        if (p.toString() == wanted) return
        if (doing.isNotEmpty()) stop()
        wanted = p.toString()
        e.command("set_instrument", p)
        heard = null; sounding = false; steadyMidi = null; chord = null; trail.clear(); recent.clear()
    }

    // --- playing and recording ---

    // Another app starts to play, or a call comes in: what we play stops. A take ends there, and is kept.
    private val focus = AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
        .setAudioAttributes(AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
        .setWillPauseWhenDucked(true)
        .setOnAudioFocusChangeListener({ if (it < 0) stop() }, main).build()

    private fun start(what: String, p: JSONObject) {
        if (audio.requestAudioFocus(focus) != AudioManager.AUDIOFOCUS_REQUEST_GRANTED) { problem = "Another app is playing, or you are in a call."; return }
        if (!p.has("tag")) p.put("count_in", false).put("tag", JSONObject().put("kind", what))
        engine?.command("start_jam", p)
    }
    fun stop() { engine?.command("stop_jam"); audio.abandonAudioFocusRequest(focus) }

    fun startMetronome() {
        settings.edit().putInt("bpm", bpm).putInt("beats", beats).apply()
        start(METRONOME, JSONObject().put("duration_sec", metronomeSeconds(bpm, beats)).put("loop", true).put("bpm", bpm)
            .put("beats_per_bar", beats).put("metronome_enabled", true).put("record", false))
    }
    fun record() = start(TAKE, JSONObject().put("duration_sec", 3600).put("record_sound", true))
    fun hear(take: Take) { mix(1f, 1f); start("hear ${take.id}", JSONObject().put("audio_path", take.sound.path).put("record", false)) }

    // --- songs ---

    var practice by mutableStateOf<Practice?>(null)
    val octave by derivedStateOf { practice?.let { p -> p.octave ?: bestOctave(p.part.notes.map { it.pitch + p.steps }, kind, key) } ?: 0 }
    /** The part being practised, as it is to be played: in the key chosen, in an octave the instrument has. */
    val mine by derivedStateOf { practice?.let { it.part.moved(it.steps + 12 * octave) } }
    /** The notes of the part that were played right in this pass, by id, as it goes; the score comes later and is stricter. */
    val hits = mutableStateMapOf<String, Boolean>()

    private fun follow(t: Double, heardAt: Double?) {
        val p = practice?.takeIf { !listening } ?: return
        if (t < hitsAt) hits.clear()  // the next pass of a loop
        hitsAt = t
        if (kind == Kind.CHORDS) p.chords.forEachIndexed { i, h -> if (t >= h.start && t < h.end && chord?.let { movedChord(it.symbol, 1) == movedChord(h.symbol, 1) } == true) hits["chord $i"] = true }  // C♯ is D♭
        else for (n in mine!!.notes) {
            if (n.start > t) break
            if (n.id in hits) continue
            val right = if (kind == Kind.KEYBOARD) t < n.start + n.dur && n.pitch in keys
                else heardAt != null && sounding && heard?.settled == true && heardAt >= n.start && heardAt < n.start + n.dur && abs(heard!!.midi - n.pitch) < 0.5
            if (right) hits[n.id] = true
        }
    }
    private var hitsAt = 0.0

    var listening by mutableStateOf(false); private set  // to the song, without playing along

    /** From the phone's own speaker the microphone would hear the song and score that: then it stays silent but for the clicks. */
    val silent get() = speaker && kind != Kind.KEYBOARD
    private fun mixSong(p: Practice) = if (silent && !listening) mix(0f, 0f) else mix(p.others, if (listening) maxOf(p.mine, 0.6f) else p.mine)

    /** The song's other parts are the backing; the player's own can be turned down by itself. [listen]: only to hear it, nothing is kept or scored. */
    fun play(p: Practice, listen: Boolean = false) {
        listening = listen
        val song = p.song
        val part = mine!!
        report = null; hits.clear()
        mixSong(p)
        val notes = { ps: List<SongPart> -> JSONArray().also { a -> for (p in ps) for (n in p.notes) a.put(JSONArray().put(n.pitch).put(n.start).put(n.dur).put(n.velocity)) } }
        val expected = JSONArray()
        if (kind == Kind.HARMONICA) for (n in part.notes) harpSpot(n.pitch, key)?.let {
            expected.put(JSONObject().put("start_sec", n.start).put("end_sec", n.start + n.dur).put("hole", it.hole).put("breath", if (it.draw) "draw" else "blow").put("bend", it.bend))
        }
        start(SONG, JSONObject().apply { if (p.recorded) put("audio_path", song.recording!!.path) }.put("synth", JSONObject().put("backing", notes(if (p.recorded) emptyList() else (song.parts - p.part).map { it.moved(p.steps) })).put("part", notes(listOf(part)))).put("duration_sec", song.end)
            .put("loop_start_sec", p.start).put("loop_end_sec", p.end).put("loop", p.loop).put("playback_rate", p.speed.toDouble()).put("expected", expected)
            .put("bpm", song.bpm).put("beats_per_bar", song.beats).put("beat_offset_sec", song.bars[0].start).put("metronome_enabled", p.click && song.steady).put("count_in", song.bpm > 0)
            .put("record", !listen).put("record_sound", !listen).put("tag", JSONObject().put("kind", SONG).put("song_id", song.item.id).put("track_id", part.id).put("title", song.item.title)
                .put("steps", p.steps).put("octave", octave).put("how", listOfNotNull(if (kind == Kind.CHORDS) "Chords" else part.name, kind.label.takeIf { kind != Kind.CHORDS }, if (p.speed != 1f) "${(p.speed * 100).roundToInt()} % speed" else null,
                    if (p.from > 1 || p.to < song.bars.size) "bars ${p.from} to ${p.to}" else null).joinToString(", "))))
    }
    private fun mix(others: Float, part: Float) { engine?.command("set_mix", JSONObject().put("recording", others.toDouble()).put("part", part.toDouble())) }

    /** The take's notes against the part it was played to; null if there was nothing to hear or to compare with. */
    private fun scoreLater(m: JSONObject) {
        val tag = m.getJSONObject("tag")
        val id = tag.getString("song_id")
        val song = practice?.song?.takeIf { s -> s.item.id == id && s.parts.any { it.id == tag.getString("track_id") } } ?: lessons.drill(tag.getString("track_id"))?.song() ?: songs.all.find { it.id == id }?.let { runCatching { songs.open(it) }.getOrNull() } ?: return
        val part = song.parts.find { it.id == tag.getString("track_id") }?.moved(tag.optInt("steps") + 12 * tag.optInt("octave")) ?: return
        val how = Kind.entries.find { it.id == m.getJSONObject("instrument").getString("kind") }
        val take = m.getJSONObject("takes").optJSONObject(if (how == Kind.KEYBOARD) "midi" else "audio") ?: run { problem = "Nothing was heard, so there is no score."; return }
        if (song.chordsOnly && how != Kind.CHORDS) { problem = "The take is saved. This song has only its chords: choose Chords under You play to be scored."; return }
        val ref = if (how == Kind.CHORDS) song.chordTrack?.let { movedChords(it, tag.optInt("steps")) } ?: run { problem = "This song has no chords to compare with."; return } else part.json
        val jam = m.getJSONObject("jam")
        val job = JSONObject().put("ref", ref).put("take", take).put("instrument", when (how) { Kind.KEYBOARD -> "midi"; Kind.CHORDS -> "chords"; else -> "audio" })
            .put("loop", JSONArray().put(jam.getDouble("loop_start_sec")).put(jam.getDouble("loop_end_sec"))).put("end_sec", jam.getDouble("end_sec"))
        thread {
            val r = Engine.score(job)
            main.post {
                if (r.has("error")) problem = "The take is saved, but it could not be scored: ${r.getString("error")}."
                else try { takes.addReport(m.getString("take_id"), r); report = Report(r); syncNow() } catch (e: IOException) { problem = "The score could not be saved. Is the phone's storage full?" }
            }
        }
    }

    /** A file the player chose: opened once it is read, unless a song is playing by then. */
    fun import(uri: Uri) {
        importing = true; problem = null
        thread {  // the other app answers these, and can be slow
            val found = runCatching {
                val name = app.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { if (it.moveToFirst()) it.getString(0) else null } ?: "Song"
                val open = { app.contentResolver.openInputStream(uri) ?: throw IOException("nothing to read") }
                if (!isRecording(name, app.contentResolver.getType(uri))) return@runCatching name to open
                if (server == null) throw Unreadable("F0Craft's server finds the notes and chords in recordings. Connect yours in Setup, or add a MIDI file or a MusicXML score.")
                // The server tells by the name's ending what it gets; some apps leave that out.
                open().use { sync.send(if (isRecording(name, null)) name else name + ending(app.contentResolver.getType(uri)), it) }
                null
            }
            main.post {
                found.onFailure { importing = false; Log.w("F0Craft", "file not read", it); problem = if (it is Unreadable) it.message else "The file could not be read." }
                    .onSuccess { f ->
                        if (f == null) { importing = false; tab = Tab.SONGS; practice = practice?.takeIf { doing == SONG }; coming = waitingNow(); syncNow() }
                        else import({ if (doing != SONG) { report = null; practice = Practice(songs.open(it), kind); tab = Tab.SONGS }; syncNow() }) { f.second().use { it.readSong() } to f.first }
                    }
            }
        }
    }
    /** [read] gives the file and its name; it runs off the main thread. */
    private fun import(added: (SongItem) -> Unit, read: () -> Pair<ByteArray, String>) {
        importing = true; problem = null
        thread {
            val result = runCatching { read().let { (data, name) -> songs.save(importSong(data, name)) } }
            main.post {
                importing = false
                result.onSuccess { songs.show(it); added(it) }.onFailure {
                    Log.w("F0Craft", "song not imported", it)
                    problem = if (it is Unreadable) it.message else "The song could not be read or saved."
                }
            }
        }
    }
    init {
        if (!settings.getBoolean("first song", false)) {
            settings.edit().putBoolean("first song", true).apply()
            import({}) { app.assets.open("ode-to-joy.musicxml").use { it.readBytes() } to "Ode to Joy" }
        }
    }

    // --- the player's server ---

    private fun waitingNow() = sync.waiting().map { Coming(it.name, null) }

    fun connect(address: String, code: String) {
        val s = try { Server.of(address, code) } catch (e: Unreadable) { away = e.message; return }
        connecting = true; away = null
        thread {
            val r = runCatching { s.get("/sync") }
            main.post {
                connecting = false
                r.onFailure { away = if (it is IOException) it.message else "The server gave an answer F0Craft doesn't know. Are both up to date?" }.onSuccess {
                    settings.edit().putString("server host", s.host).putInt("server port", s.port).putString("server code", s.code).putStringSet("removed", emptySet()).apply()
                    server = s
                    syncNow()
                }
            }
        }
    }
    fun disconnect() {
        settings.edit().remove("server host").remove("server port").remove("server code").apply()
        server = null; away = null; elsewhere = emptyList(); coming = emptyList(); recordingsWait = false
    }
    fun welcome() { settings.edit().putBoolean("welcomed", true).apply(); welcomed = true }

    private val removed get() = settings.getStringSet("removed", emptySet())!!
    private fun remove(id: String, gone: Boolean) = settings.edit().putStringSet("removed", if (gone) removed + id else removed - id).apply()
    /** From this phone only: what the server has stays there, and isn't fetched again unless it is asked for. */
    fun delete(s: SongItem) { lessons.delete(s.id); if (server != null) { remove(s.id, true); elsewhere = elsewhere + Elsewhere(s.id, s.title) }; songs.delete(s) }
    fun delete(t: Take) { if (server != null) remove(t.id, true); takes.delete(t) }
    fun fetch(e: Elsewhere) { remove(e.id, false); elsewhere = elsewhere - e; syncNow() }

    /** The song whose exercises are being written; that takes the server minutes. */
    var asking by mutableStateOf<String?>(null); internal set
    fun askForExercises(t: Take) {
        val s = server ?: return
        asking = t.song; problem = null
        val instrument = t.kind?.takeIf { it != Kind.CHORDS } ?: kind
        thread {
            val r = runCatching {
                takes.forServer(t)?.let { s.post("/sessions", it) }  // if it isn't there yet; it is stored once
                val made = s.post("/tutor/lesson", JSONObject().put("session_id", t.id).put("instrument", instrument.id).put("key", t.key.ifEmpty { key }), 1_800_000)
                lessons.save(s.get("/lessons/${made.getString("lesson_id")}"))
            }
            main.post {
                asking = null
                r.onSuccess { lessons.show(it); if (it.drills.isEmpty()) problem = "The tutor found no exercise that passed the check. Ask again." }
                    .onFailure { Log.w("F0Craft", "no exercises", it); problem = when (it) { is Refused -> it.message; is IOException -> "${it.message} If it was still writing, the exercises appear here later."; else -> "The server gave an answer F0Craft doesn't know. Are both up to date?" } }
            }
        }
    }
    /** An exercise, for the instrument it was written for. [from]: what to go back to. */
    fun practise(d: Drill, l: Lesson, from: Practice) {
        if (l.kind != null) { if (l.kind == Kind.HARMONICA && l.key in HARP_KEYS) keyNow = l.key; kind = l.kind }
        report = null
        practice = Practice(d.song(), kind, d, from).apply { octave = 0; click = song.steady }
    }

    private val next = Runnable { syncNow() }
    private var again = false
    /** Compares with the server, and again every so often while the app is open. Not while something plays or records: that needs the phone. */
    fun syncNow() {
        main.removeCallbacks(next)
        val s = server ?: return
        if (!watching) return
        if (syncing) { again = true; return }
        if (doing.isNotEmpty()) { main.postDelayed(next, 5000); return }
        syncing = true
        val free = !app.getSystemService(ConnectivityManager::class.java).isActiveNetworkMetered
        val gone = removed.toSet()
        thread(priority = Thread.MIN_PRIORITY) {
            val r = runCatching { sync.run(s, gone, free) { if (doing.isNotEmpty() || server !== s) throw Paused() } }
            main.post {
                syncing = false
                if (server !== s) { if (server != null) syncNow(); return@post }
                r.onSuccess { away = null; coming = it.coming; elsewhere = it.elsewhere.filter { e -> e.id in removed }; recordingsWait = it.recordingsWait; it.failed?.let { f -> problem = f } }
                    .onFailure { if (it !is Paused) { Log.w("F0Craft", "not synced", it); away = if (it is Away) it.message else "The server gave an answer F0Craft doesn't know. Are both up to date?" }; coming = waitingNow() }
                if (again) { again = false; syncNow() } else main.postDelayed(next, if (r.isFailure) 20_000 else if (coming.isNotEmpty()) 3_000 else 60_000)
            }
        }
    }
    private class Paused : Exception()
    private var watching = false
    /** While the app is on screen. */
    fun watch(on: Boolean) { watching = on; if (on) syncNow() else main.removeCallbacks(next) }

    // --- delay ---

    fun tell(what: String) { problem = what }

    val muted get() = audio.getStreamVolume(AudioManager.STREAM_MUSIC) == 0
    fun measureDelay() { if (doing.isNotEmpty()) stop(); engine?.command("start_calibration") }

    // --- once per frame of the screen ---

    fun frame() {
        for (m in engine?.messages() ?: return) heard(m)
    }

    internal fun heard(m: JSONObject) {
        when (m.getString("type")) {
            "telemetry" -> telemetry(m)
            // Told that it is saved only once it is: until then the engine keeps it.
            "session_take" -> if (m.optJSONObject("tag")?.optString("kind") in setOf(TAKE, SONG) && !m.isNull("sound_path")) {
                if (takes.save(m)) {
                    engine?.command("take_saved", JSONObject().put("take_id", m.getString("take_id")))
                    if (m.getJSONObject("tag").getString("kind") == SONG) scoreLater(m)
                } else problem = "The take could not be saved. Is the phone's storage full?"
            }
            "command_result" -> problem = if (m.getBoolean("ok")) null else m.getString("detail").replaceFirstChar { it.uppercase() } + "."
        }
    }

    private fun telemetry(t: JSONObject) {
        val now = t.getLong("sample_clock")
        t.optJSONObject("audio_input")?.let { hear(it, now) }
        chord = t.optJSONObject("chord")?.let { c ->
            val other = c.getJSONObject("alternative")
            Chord(pretty(c.getString("symbol")), (c.getDouble("confidence") * 100).roundToInt(),
                if (other.getDouble("confidence") > 0.15 && other.getString("symbol") != "N") pretty(other.getString("symbol")) else "")
        }
        t.getJSONArray("active_midi_notes").let { a -> List(a.length()) { a.getJSONObject(it).getInt("note") } }.let { if (it != keys) keys = it }
        val jam = t.optJSONObject("jam")
        val before = doing
        doing = jam?.optJSONObject("tag")?.optString("kind") ?: ""
        if (doing.isEmpty() && before.isNotEmpty()) audio.abandonAudioFocusRequest(focus)  // it ended by itself
        elapsed = jam?.getDouble("elapsed_sec")?.coerceAtLeast(0.0) ?: 0.0
        songTime = if (doing == SONG) t.real("song_time_sec") ?: jam!!.getDouble("region_start_sec") else null
        songTime?.let { follow(it, heard?.songTime) }
        countIn = if (doing == SONG && t.getString("transport_state") == "count_in") ceil(-jam!!.getDouble("elapsed_sec") / jam.getDouble("playback_rate") * jam.getDouble("bpm") / 60).toInt().coerceAtLeast(1) else 0
        countingIn = doing == SONG && t.getString("transport_state") == "count_in"
        beat = if (doing == METRONOME) (elapsed * jam!!.getDouble("bpm") / 60).toInt() else -1
        devices(t.getJSONObject("audio_links"))
        val c = t.getJSONObject("calibration")
        if (delay == null || delay?.state != c.getString("state") || delay?.samples != c.getLong("round_trip_samples"))
            delay = Delay(c.getString("state"), c.getString("source"), c.getDouble("round_trip_ms"), c.getLong("round_trip_samples"), c.getDouble("spread_ms"))
        keepDelay(delay!!)
        clock = now
    }

    private fun hear(a: JSONObject, now: Long) {
        levelDb = a.getDouble("rms_db")
        humHz = a.optInt("hum_hz")
        levels += now to levelDb
        while (levels.first().first < now - 3 * RATE) levels.removeFirst()
        quietDb = if (levels.last().first - levels.first().first < 2 * RATE) null else levels.minOf { it.second }

        val sample = a.getLong("sample_index")
        if (a.getBoolean("pitched")) {
            val h = a.optJSONObject("harmonica")
            val n = Heard(sample, a.getDouble("midi_float"), a.getDouble("cents_offset"), a.getBoolean("settled"), h?.getString("state") ?: "",
                h?.let { Harp(it.getInt("hole"), it.getString("breath") == "draw", it.getInt("bend_semitones"), it.getBoolean("ambiguous")) },
                a.real("aligned_song_time_sec"))
            heard = n
            sounding = true
            if (trail.lastOrNull()?.sample != sample) trail += n
            if (n.settled) {
                if (recent.lastOrNull()?.let { kotlin.math.abs(it.midi - n.midi) > 0.7 } == true) { recent.clear(); steadyAt = 0 }
                if (recent.lastOrNull()?.sample != sample) recent += n
                while (recent.first().sample < sample - 3 * RATE / 10) recent.removeFirst()
                if (SystemClock.uptimeMillis() - steadyAt > 120) {  // digits that change faster can't be read
                    steadyAt = SystemClock.uptimeMillis()
                    steadyMidi = recent.map { it.midi }.sorted()[recent.size / 2]
                    steadyCents = recent.map { it.cents }.sorted()[recent.size / 2]
                }
            }
        } else {
            if (sounding) trail += null
            sounding = false
            recent.clear(); steadyAt = 0
            if (heard.let { it != null && it.sample < now - HOLD }) { heard = null; steadyMidi = null }
        }
        while (trail.isNotEmpty() && trail.first().let { it == null || it.sample < now - (TRAIL_SECONDS + 1) * RATE }) trail.removeFirst()
    }

    private fun devices(links: JSONObject) {
        val ids = links.getString("mic_port") + links.getString("output_port")
        if (ids == deviceIds) return
        deviceIds = ids
        val all = audio.getDevices(AudioManager.GET_DEVICES_INPUTS) + audio.getDevices(AudioManager.GET_DEVICES_OUTPUTS)
        fun find(port: String) = port.substringAfter(' ').toIntOrNull()?.let { id -> all.find { it.id == id } }
        val out = find(links.getString("output_port"))
        micName = name(find(links.getString("mic_port")), "microphone")
        outputName = name(out, "speaker")
        bluetooth = out?.type in BLUETOOTH
        speaker = out?.type == AudioDeviceInfo.TYPE_BUILTIN_SPEAKER
        if (doing == SONG) practice?.let(::mixSong)  // headphones pulled out or put in while it plays
    }

    // Measured once per pair of devices, and used again whenever they are back.
    private fun keepDelay(d: Delay) {
        val pair = "$micName > $outputName"
        if (d.state == "done" && d.source == "measured") {
            if (delays.getLong(pair, 0) != d.samples) delays.edit().putLong(pair, d.samples).apply()
        } else if (d.state == "uncalibrated" && restored != deviceIds) {
            restored = deviceIds
            delays.getLong(pair, 0).let { if (it > 0) engine?.command("set_calibration", JSONObject().put("round_trip_samples", it)) }
        }
    }

    private fun name(d: AudioDeviceInfo?, what: String) = when (d?.type) {
        null -> "The phone's $what"
        AudioDeviceInfo.TYPE_BUILTIN_MIC, AudioDeviceInfo.TYPE_BUILTIN_SPEAKER, AudioDeviceInfo.TYPE_BUILTIN_EARPIECE -> "The phone's $what"
        AudioDeviceInfo.TYPE_WIRED_HEADPHONES, AudioDeviceInfo.TYPE_WIRED_HEADSET -> "Wired headphones"
        in BLUETOOTH -> "Bluetooth ${d.productName}"
        else -> "${d.productName}"
    }

    companion object {
        const val METRONOME = "metronome"
        const val TAKE = "free"
        const val SONG = "song"
        const val RATE = 48000L
        const val TRAIL_SECONDS = 6L
        private const val HOLD = 3 * RATE / 2
        private const val UNPROCESSED = 9  // AAudio's number
        private val BLUETOOTH = setOf(AudioDeviceInfo.TYPE_BLUETOOTH_A2DP, AudioDeviceInfo.TYPE_BLUETOOTH_SCO, AudioDeviceInfo.TYPE_BLE_HEADSET, AudioDeviceInfo.TYPE_BLE_SPEAKER)
    }
}
