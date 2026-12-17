package f0craft.live

import kotlin.math.abs
import kotlin.math.floor
import kotlin.math.roundToInt

// How notes are written: the same as the desktop's ui/src/instrument.ts.

val NOTE = listOf("C", "C♯", "D", "E♭", "E", "F", "F♯", "G", "A♭", "A", "B♭", "B")
fun letter(midi: Int) = NOTE[midi.mod(12)]
fun octave(midi: Int) = Math.floorDiv(midi, 12) - 1
fun noteName(midi: Int) = letter(midi) + octave(midi)

enum class Kind(val id: String, val label: String, val hint: String) {
    GUITAR("guitar", "Guitar", "Play a single note"),
    VOICE("voice", "Voice", "Sing a note"),
    KEYBOARD("keyboard", "Piano or keyboard by USB", "Play a key"),
    HARMONICA("harmonica", "Harmonica", "Play a note"),
    CHORDS("chords", "Chords on guitar or piano", "Strum or hold a chord"),
    MELODIC("melodic", "Other instrument, one note at a time", "Play a note"),
}

/** As the engine names them, with how they are written. */
val HARP_KEYS = listOf("G", "Ab", "A", "Bb", "B", "C", "Db", "D", "Eb", "E", "F", "F#")
fun pretty(symbol: String) = symbol.replaceFirst(Regex("^([A-G])#"), "$1♯").replaceFirst(Regex("^([A-G])b"), "$1♭")

/** Low E to high E. */
val GUITAR = listOf(40, 45, 50, 55, 59, 64)
fun nearestString(midi: Double) = GUITAR.minBy { abs(it - midi) }

/** Harmonica tab: − marks a draw, one ' per half step of bend. */
fun harpTab(hole: Int, draw: Boolean, bend: Int) = "${if (draw) "−" else ""}$hole${"'".repeat(-bend)}"

private val CHORDS = listOf(
    listOf(0, 4, 7) to "", listOf(0, 3, 7) to "m", listOf(0, 3, 6) to "dim", listOf(0, 4, 8) to "aug", listOf(0, 5, 7) to "sus4",
    listOf(0, 2, 7) to "sus2", listOf(0, 4, 7, 10) to "7", listOf(0, 4, 7, 11) to "maj7", listOf(0, 3, 7, 10) to "m7",
    listOf(0, 3, 6, 10) to "m7♭5", listOf(0, 3, 6, 9) to "dim7",
)

/** The chord that held keys form, when it is a common one. */
fun chordName(notes: List<Int>): String? {
    val pcs = notes.map { it.mod(12) }.distinct().sorted()
    if (pcs.size < 3) return null
    for (root in pcs) {
        val shape = pcs.map { (it - root).mod(12) }.sorted()
        val name = CHORDS.find { it.first == shape }?.second ?: continue
        val bass = notes.min().mod(12)
        return NOTE[root] + name + if (bass != root) "/${NOTE[bass]}" else ""
    }
    return null
}

/** How far a pitch is from the note it should be, in words. */
const val IN_TUNE = 5  // cents
fun offBy(cents: Double): String = when {
    abs(cents).roundToInt() <= IN_TUNE -> "in tune"
    cents > 0 -> "${cents.roundToInt()} cents sharp"
    else -> "${-cents.roundToInt()} cents flat"
}

/** What to do with a string that should sound [want]. */
fun tuneString(midi: Double, want: Int): String {
    val cents = (midi - want) * 100
    val far = if (abs(cents) < 100) "${abs(cents).roundToInt()} cents" else "%.1f half steps".format(abs(cents) / 100)
    return when {
        abs(cents).roundToInt() <= IN_TUNE -> "in tune"
        cents < 0 -> "$far too low: tighten"
        else -> "$far too high: loosen"
    }
}

/** Whole bars of at least 8 seconds for the engine to repeat. */
fun metronomeSeconds(bpm: Int, beats: Int): Double = (60.0 / bpm * beats).let { bar -> bar * (floor(8 / bar) + 1) }

/** The tempo of the last taps, given the times between them, or null if there are too few. */
fun tapTempo(times: List<Long>): Int? {
    val gaps = times.zipWithNext { a, b -> b - a }.takeLast(8)
    return if (gaps.isEmpty()) null else (60_000.0 / gaps.sorted()[gaps.size / 2]).roundToInt().coerceIn(30, 300)
}
