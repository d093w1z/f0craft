package f0craft.live

import android.media.midi.MidiDevice
import org.json.JSONObject

/** The C++ live engine (engine-rt/src/apps/f0craft_android.cpp). Speaks the same JSON as the desktop's. */
class Engine(takesFolder: String, inputPreset: Int) : AutoCloseable {
    private var handle = open(takesFolder.toByteArray(), inputPreset)

    fun command(action: String, params: JSONObject = JSONObject()) =
        command(handle, JSONObject().put("type", "command").put("action", action).put("params", params).toString().toByteArray())

    /** What the engine said since the last call. Telemetry stops a second after the last call. */
    fun messages(): List<JSONObject> = String(messages(handle)).lineSequence().filter { it.isNotEmpty() }.map(::JSONObject).toList()
    fun describe() = String(describe(handle))
    /** When a sample of the engine's clock was heard, in microseconds since 1970; 0 if not known yet. */
    fun heardAtUs(sample: Long) = heardAtUs(handle, sample)
    fun addMidi(id: Int, device: MidiDevice) = addMidi(handle, id, device)
    fun removeMidi(id: Int) = removeMidi(handle, id)

    override fun close() {
        if (handle != 0L) close(handle)
        handle = 0
    }

    private external fun open(takes: ByteArray, preset: Int): Long
    private external fun close(h: Long)
    private external fun command(h: Long, json: ByteArray)
    private external fun messages(h: Long): ByteArray
    private external fun describe(h: Long): ByteArray
    private external fun heardAtUs(h: Long, sample: Long): Long
    private external fun addMidi(h: Long, id: Int, device: MidiDevice)
    private external fun removeMidi(h: Long, id: Int)

    companion object {
        init { System.loadLibrary("f0craft_android") }

        /** A take against a part (engine-rt/src/scoring/scorer.hpp, score_json). Slow on long takes: not on the main thread. */
        fun score(job: JSONObject) = JSONObject(String(score(job.toString().toByteArray())))
        private external fun score(job: ByteArray): ByteArray
    }
}
