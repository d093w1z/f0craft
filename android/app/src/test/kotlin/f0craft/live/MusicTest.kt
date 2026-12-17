package f0craft.live

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class MusicTest {
    @Test fun names() {
        assertEquals("C4", noteName(60)); assertEquals("B♭1", noteName(34)); assertEquals("C-1", noteName(0))
        assertEquals("−3''", harpTab(3, true, -2)); assertEquals("4", harpTab(4, false, 0))
        assertEquals("F♯m7", pretty("F#m7")); assertEquals("B♭", pretty("Bb")); assertEquals("B", pretty("B"))
    }
    @Test fun chords() {
        assertEquals("Am", chordName(listOf(57, 60, 64))); assertEquals("C/E", chordName(listOf(52, 60, 67, 72)))
        assertEquals("G7", chordName(listOf(55, 59, 62, 65))); assertNull(chordName(listOf(60, 64)))
    }
    @Test fun tuning() {
        assertEquals(45, nearestString(46.0)); assertEquals("in tune", tuneString(45.04, 45))
        assertEquals("30 cents too low: tighten", tuneString(39.7, 40)); assertEquals("2.5 half steps too high: loosen", tuneString(42.5, 40))
        assertEquals("12 cents flat", offBy(-12.2)); assertEquals("in tune", offBy(5.4))
    }
    @Test fun tempo() {
        assertEquals(120, tapTempo(listOf(0, 500, 1010, 1500))); assertNull(tapTempo(listOf(0)))
        val s = metronomeSeconds(90, 3)
        assertEquals(0.0, (s / 2 + 0.5) % 1 - 0.5, 1e-9)  // whole bars of 2 s
    }
}
