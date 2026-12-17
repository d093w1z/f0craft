package f0craft.live

import android.Manifest.permission.RECORD_AUDIO
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.media.AudioDeviceInfo
import android.media.AudioManager
import android.media.midi.MidiDeviceInfo
import android.media.midi.MidiManager
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.view.Choreographer
import android.view.WindowManager
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import org.json.JSONObject
import java.io.File
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.roundToInt
import kotlin.math.sin

/**
 * P14's bare test app: shows what the engine hears, and runs the phase's checks by itself, so the
 * phone needs no cable meanwhile. Results go to results.txt in the app's own folder and the log:
 *
 *     adb shell am start -n f0craft.live/.CheckActivity -e run calibrate|delay|soak [-e minutes 30]
 *     adb shell cat /sdcard/Android/data/f0craft.live/files/results.txt
 */
class CheckActivity : Activity(), Choreographer.FrameCallback {
    private var engine: Engine? = null
    private lateinit var screen: TextView
    private lateinit var report: TextView
    private val main = Handler(Looper.getMainLooper())
    private var check: Check? = null
    private var waiting: Intent? = null
    private var visible = false
    private var preset = UNPROCESSED

    private val midi by lazy { getSystemService(MidiManager::class.java) }
    private val midiWatcher = object : MidiManager.DeviceCallback() {
        override fun onDeviceAdded(info: MidiDeviceInfo) = plugIn(info)
        override fun onDeviceRemoved(info: MidiDeviceInfo) { engine?.removeMidi(info.id) }
    }

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        // The screen's fastest mode: less waiting between hearing and seeing.
        screenNow.supportedModes.filter { it.physicalWidth == screenNow.mode.physicalWidth }.maxBy { it.refreshRate }
            .let { m -> window.attributes = window.attributes.apply { preferredDisplayModeId = m.modeId } }
        screen = TextView(this).apply { textSize = 22f }
        report = TextView(this).apply { textSize = 13f; setTextIsSelectable(true) }
        val page = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            fitsSystemWindows = true
            setPadding(40, 40, 40, 40)
            addView(screen)
            for ((label, run) in listOf("Measure the delay (beeps, 1 minute)" to "calibrate", "Sound to screen (beeps, 20 seconds)" to "delay",
                                        "30 minutes without dropouts (silent)" to "soak"))
                addView(Button(context).apply { text = label; setOnClickListener { begin(run, 30) } })
            addView(report)
        }
        setContentView(ScrollView(this).apply { addView(page) })
        waiting = intent
        if (checkSelfPermission(RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) open() else requestPermissions(arrayOf(RECORD_AUDIO), 1)
        midi?.registerDeviceCallback(midiWatcher, main)
    }

    override fun onRequestPermissionsResult(code: Int, permissions: Array<String>, results: IntArray) {
        if (results.firstOrNull() == PackageManager.PERMISSION_GRANTED) open()
        else screen.text = "F0Craft needs the microphone to hear you play. Allow it in Settings, Apps, F0Craft."
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        fromIntent(intent)
    }

    override fun onResume() { super.onResume(); visible = true; Choreographer.getInstance().postFrameCallback(this) }
    override fun onPause() { super.onPause(); visible = false }
    override fun onDestroy() {
        midi?.unregisterDeviceCallback(midiWatcher)
        engine?.close()
        super.onDestroy()
    }

    fun open() {
        engine?.close()
        engine = null
        try {
            engine = Engine(File(cacheDir, "check-takes").apply { mkdirs() }.path, preset).also { it.command("set_instrument", JSONObject().put("kind", "melodic")) }
        } catch (e: java.io.IOException) {
            screen.text = e.message
            return
        }
        @Suppress("DEPRECATION") midi?.devices?.forEach(::plugIn)
        waiting?.let { waiting = null; fromIntent(it) }  // emptied first: it opens the engine again
    }

    private fun plugIn(info: MidiDeviceInfo) {
        if (info.outputPortCount == 0) return
        val into = engine
        midi.openDevice(info, { device -> if (device != null && engine === into) into?.addMidi(info.id, device) }, main)
    }

    private fun fromIntent(i: Intent) {
        if (check != null) return say("another check is still running")
        when (i.getStringExtra("preset")) { "recognition" -> preset = RECOGNITION; "performance" -> preset = PERFORMANCE; "unprocessed" -> preset = UNPROCESSED }
        i.getStringExtra("run")?.let { run -> open(); begin(run, i.getStringExtra("minutes")?.toIntOrNull() ?: 30) }
    }

    private fun begin(run: String, minutes: Int) {
        val e = engine ?: return
        if (check != null) return say("another check is still running")
        if (run != "soak") {  // the mic must hear the beeps
            val audio = getSystemService(AudioManager::class.java)
            if (audio.getDevices(AudioManager.GET_DEVICES_OUTPUTS).any { it.type == AudioDeviceInfo.TYPE_BLUETOOTH_A2DP || it.type == AudioDeviceInfo.TYPE_BLE_HEADSET })
                return say("$run: disconnect Bluetooth first, so the beeps come from the phone's speaker")
            if (audio.getStreamVolume(AudioManager.STREAM_MUSIC) == 0) return say("$run: turn the media volume up to about half first")
        }
        check = when (run) { "calibrate" -> Calibrate(); "delay" -> Delay(); "soak" -> Soak(minutes); else -> return }
        say("$run: started, input preset $preset")
        ages.clear(); levels.clear()
        check?.start(e)
    }

    private fun done(result: String) { check = null; say(result); say("  ${agesText()}"); engine?.let { say("  ${it.describe()}") } }

    private fun say(line: String) {
        Log.i("F0CraftTest", line)
        report.text = "$line\n${report.text}"
        File(getExternalFilesDir(null), "results.txt").appendText("${java.time.LocalDateTime.now().withNano(0)} $line\n")
    }

    override fun doFrame(frameNanos: Long) {
        if (visible) Choreographer.getInstance().postFrameCallback(this)
        val e = engine ?: return
        for (m in e.messages()) {
            check?.heard(e, m)
            if (m.getString("type") == "telemetry") draw(m)
            if (m.getString("type") == "session_take") e.command("take_saved", JSONObject().put("take_id", m.getString("take_id")))
        }
    }

    /** From the tracker having the last sound it needed to this moment, in ms. */
    private fun age(t: JSONObject, heard: JSONObject): Double {
        val ready = heard.getLong("sample_index") + 640 + 256  // PitchTracker labels a frame 640 samples before its end, and waits one step of 256
        return (System.currentTimeMillis() * 1000 - t.getLong("epoch_us")) / 1000.0 + (t.getLong("sample_clock") - ready) / 48.0
    }
    private val ages = ArrayList<Double>()
    private val levels = ArrayList<Double>()
    private fun agesText() = ages.sorted().let { v ->
        if (v.isEmpty()) "none" else "tracker to app %.0f ms, 95%% under %.0f, at most %.0f; screen %.0f Hz, battery saver ${if (getSystemService(android.os.PowerManager::class.java).isPowerSaveMode) "ON" else "off"}".format(v[v.size / 2], v[v.size * 95 / 100], v.last(), screenNow.refreshRate)
    }.plus(levels.sorted().let { v -> if (v.isEmpty()) "" else "; level usually %.0f dB, 95%% under %.0f, loudest %.0f".format(v[v.size / 2], v[v.size * 95 / 100], v.last()) })
        .also { ages.clear(); levels.clear() }

    private fun draw(t: JSONObject) {
        val heard = t.optJSONObject("audio_input")
        if (check != null && heard != null) levels += heard.getDouble("rms_db")
        if (check != null && heard != null && t.getLong("epoch_us") > 0) ages += age(t, heard)
        val keys = t.getJSONArray("active_midi_notes")
        val note = if (heard?.getBoolean("pitched") == true) name(heard.getDouble("midi_float")) else "no pitch"
        screen.text = "$note\nlevel ${heard?.getDouble("rms_db")?.roundToInt() ?: "?"} dB\n" +
            "keys ${(0 until keys.length()).joinToString(" ") { name(keys.getJSONObject(it).getDouble("note")) }}\n" +
            "lost ${t.getJSONObject("stats").getLong("lost_samples")} samples\n" +
            "round trip ${t.getJSONObject("calibration").let { if (it.getString("state") == "done") "%.1f ms".format(it.getDouble("round_trip_ms")) else it.getString("state") }}"
    }

    private fun name(midi: Double): String {
        val n = midi.roundToInt()
        return "${"C C# D D# E F F# G G# A A# B".split(" ")[n.mod(12)]}${n / 12 - 1} ${"%+d".format(((midi - n) * 100).roundToInt())}"
    }

    // --- the checks ---

    private interface Check { fun start(e: Engine); fun heard(e: Engine, m: JSONObject) }

    /** Measures the round trip five times with new streams each time: a stored value must still hold then. */
    private inner class Calibrate : Check {
        val trips = mutableListOf<Double>()
        var asked = false
        var left = 5
        override fun start(e: Engine) { asked = false; main.postDelayed({ engine?.command("start_calibration"); asked = true }, 2000) }
        override fun heard(e: Engine, m: JSONObject) {
            val c = m.optJSONObject("calibration") ?: return
            val state = c.getString("state")
            if (!asked || state != "done" && state != "failed") return
            asked = false
            if (state == "done") trips += c.getDouble("round_trip_ms")
            say("  round trip ${"%.2f".format(c.getDouble("round_trip_ms"))} ms, spread ${"%.2f".format(c.getDouble("spread_ms"))}, system says " +
                "${"%.2f".format(c.getDouble("reported_ms"))}, ${c.getInt("bursts_detected")} of ${c.getInt("bursts_attempted")} heard ${c.optString("error")}")
            if (--left > 0) { main.post { open(); engine?.let(::start) }; return }
            val spread = if (trips.isEmpty()) Double.NaN else trips.max() - trips.min()
            done("calibrate: ${if (trips.size == 5 && spread <= 5) "PASSED" else "FAILED"}, ${trips.size} of 5 measured, ${"%.2f".format(spread)} ms apart")
        }
    }

    /** Beeps from the speaker; how long after each was heard did the screen show its pitch? */
    private inner class Delay : Check {
        val beeps = 15
        val beepHz = listOf(440.0, 587.33, 698.46)
        var startSample = -1L
        var tries = 0
        val late = mutableMapOf<Int, Double>()
        var pitched = 0
        val parts = mutableListOf<String>()
        var loudest = -120.0
        var timed = false
        override fun start(e: Engine) {
            val wav = File(cacheDir, "beeps.wav")
            writeWav(wav, beeps + 1) { t ->
                val k = t.toInt()
                val s = t - k
                if (k < beeps && s < 0.4) 0.5 * minOf(1.0, s / 0.005, (0.4 - s) / 0.02) * sin(2 * PI * beepHz[k % 3] * s) else 0.0
            }
            main.postDelayed({ engine?.command("start_jam", JSONObject().put("audio_path", wav.path)) }, 1500)
        }
        override fun heard(e: Engine, m: JSONObject) {
            if (m.getString("type") == "command_result" && !m.getBoolean("ok")) return done("delay: FAILED, ${m.getString("detail")}")
            if (m.getString("type") == "session_take") {
                val v = late.values.sorted()
                val worst = v.lastOrNull() ?: Double.NaN
                return done("delay: ${if (v.size >= beeps - 1 && worst < 100) "PASSED" else "FAILED"}, ${v.size} of $beeps beeps seen, " +
                    "typically ${"%.0f".format(v.getOrElse(v.size / 2) { Double.NaN })} ms, at most ${"%.0f".format(worst)} ms; " +
                    "a pitch in $pitched updates, loudest ${loudest.roundToInt()} dB, output ${if (timed) "timed" else "NOT timed"}; to the tracker + to the app: ${parts.joinToString(" ")}")
            }
            val jam = m.optJSONObject("jam") ?: return
            if (startSample < 0) startSample = m.getLong("sample_clock") - (jam.getDouble("elapsed_sec") * 48000).toLong()
            val heard = m.optJSONObject("audio_input") ?: return
            loudest = maxOf(loudest, heard.getDouble("rms_db"))
            if (!heard.getBoolean("pitched")) return
            pitched++
            val nowUs = System.currentTimeMillis() * 1000
            val from = e.heardAtUs(startSample)
            if (from == 0L) return
            timed = true
            val k = ((nowUs - from) / 1_000_000).toInt()
            if (k !in 0 until beeps || k in late) return
            if (abs(1200 * kotlin.math.log2(heard.getDouble("freq_hz") / beepHz[k % 3])) > 50) {
                parts += "(%.0f Hz after %.0f)".format(heard.getDouble("freq_hz"), (nowUs - from) / 1000.0 - k * 1000)
                return
            }
            val frame = 1000.0 / screenNow.refreshRate  // what is set now is shown with the next frame, at the earliest
            late[k] = (nowUs - from) / 1000.0 - k * 1000 + frame
            parts += "%.0f+%.0f".format(late[k]!! - frame - age(m, heard), age(m, heard))
        }
    }

    /** Half an hour of playing silence and listening. */
    private inner class Soak(val minutes: Int) : Check {
        var from = -1L
        var told = 0L
        var lost0 = 0L
        var lostBefore = 0L
        override fun start(e: Engine) = main.postDelayed({
            engine?.command("start_jam", JSONObject().put("duration_sec", 60).put("loop", true))
        }, 3000).let {}
        override fun heard(e: Engine, m: JSONObject) {
            if (m.optJSONObject("jam") == null) return
            val stats = m.getJSONObject("stats")
            val clock = m.getLong("sample_clock")
            if (from < 0) { from = clock; told = clock; lost0 = stats.getLong("lost_samples") }
            val lost = stats.getLong("lost_samples") - lost0
            val drops = stats.getLong("input_drops")
            if (lost != lostBefore) { say("  lost ${lost - lostBefore} samples just now; ${e.describe()}"); lostBefore = lost }
            val min = (clock - from) / 48000.0 / 60
            if (clock - told >= 60 * 48000) { told = clock; say("  ${min.roundToInt()} min: lost $lost samples, $drops blocks; ${e.describe()}") }
            if (min >= minutes) {
                e.command("stop_jam")
                done("soak: ${if (lost == 0L && drops == 0L) "PASSED" else "FAILED"}, $minutes minutes, lost $lost samples, $drops blocks")
            }
        }
    }

    private fun writeWav(file: File, seconds: Int, at: (Double) -> Double) {
        val n = seconds * 48000
        val b = ByteBuffer.allocate(44 + 2 * n).order(ByteOrder.LITTLE_ENDIAN)
        b.put("RIFF".toByteArray()).putInt(36 + 2 * n).put("WAVEfmt ".toByteArray()).putInt(16).putShort(1).putShort(1)
            .putInt(48000).putInt(96000).putShort(2).putShort(16).put("data".toByteArray()).putInt(2 * n)
        for (i in 0 until n) b.putShort((at(i / 48000.0) * 32767).roundToInt().toShort())
        RandomAccessFile(file, "rw").use { it.setLength(0); it.write(b.array()) }
    }

    private companion object { const val UNPROCESSED = 9; const val RECOGNITION = 6; const val PERFORMANCE = 10 }  // AAudio's numbers
}
