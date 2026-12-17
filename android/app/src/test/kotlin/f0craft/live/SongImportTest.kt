package f0craft.live

import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Test
import java.io.File

class SongImportTest {
    private val songs = File(javaClass.getResource("/songs")!!.toURI())

    /** The desktop's document writes every default out; ours may leave those away. */
    private fun same(want: Any?, got: Any?, at: String) {
        when (want) {
            is JSONObject -> {
                for (k in want.keys()) if (got is JSONObject || k != null) same(want.get(k), (got as? JSONObject)?.opt(k), "$at.$k")
                for (k in (got as? JSONObject)?.keys()?.asSequence() ?: emptySequence()) if (k !in IGNORED) assertEquals("$at.$k", true, want.has(k))
            }
            is JSONArray -> { assertEquals("$at: count", want.length(), (got as? JSONArray)?.length() ?: 0); for (i in 0 until want.length()) same(want.get(i), (got as JSONArray).get(i), "$at[$i]") }
            is Number -> assertEquals(at, want.toDouble(), (got as? Number)?.toDouble() ?: DEFAULTS[at.substringAfterLast('.')] ?: Double.NaN, 1e-6)
            JSONObject.NULL, null -> assertEquals(at, true, got == null || got == JSONObject.NULL)
            else -> assertEquals(at, want, got)
        }
    }

    @Test fun sameAsTheDesktop() {
        val files = songs.listFiles()!!.filter { it.extension != "json" }
        assertEquals(true, files.size >= 4)
        for (f in files) same(JSONObject(File(f.path + ".json").readText()), importSong(f.readBytes(), f.name), f.name)
    }

    @Test fun playOrder() {
        fun end(vararg n: Int, backward: Int = 0, dacapo: Boolean = false) = Measure(ending = n.toSet(), backward = backward, dacapo = dacapo)
        fun check(want: String, vararg ms: Measure) = assertEquals(want, playOrder(ms.toList()).joinToString(""))
        check("012123", Measure(), Measure(forward = true), Measure(backward = 2), Measure())
        check("0001", Measure(backward = 3), Measure())
        check("01023", Measure(), end(1, backward = 2), end(2), Measure())
        check("0101023", Measure(), end(1, 2, backward = 2), end(3), Measure())
        check("0102", Measure(), end(1, backward = 2), Measure())
        check("001212", Measure(backward = 2), Measure(), Measure(backward = 2))
        check("01023434", Measure(), end(1, backward = 2), end(2), Measure(), Measure(backward = 2))
        check("010", Measure(fine = true), Measure(dacapo = true), Measure())
        check("00101", Measure(backward = 2), Measure(dacapo = true))
        check("01231245", Measure(), Measure(segno = true), Measure(tocoda = true), Measure(dalsegno = true), Measure(coda = true), Measure())
        check("010202", Measure(), end(1, backward = 2), end(2, dacapo = true))
    }

    @Test fun unreadable() {
        val midi = File(songs, "two_parts.mid").readBytes()
        val bad = listOf(ByteArray(0), "hello".toByteArray(), "<html/>".toByteArray(), "PK broken".toByteArray(), "MThd".toByteArray(), midi.copyOf(80),
            "<!DOCTYPE a [<!ENTITY b \"c\">]><score-partwise/>".toByteArray(), "<score-partwise><part-list/></score-partwise>".toByteArray(),
            "<score-partwise><part><measure><note><pitch><step>C</step><octave>4</octave></pitch><duration>1e9999</duration></note></measure></part></score-partwise>".toByteArray())
        for (b in bad) assertThrows(Unreadable::class.java) { importSong(b, "x.mid") }
    }

    private companion object {
        val IGNORED = setOf("song_id", "generator", "source_uri")
        val DEFAULTS = mapOf("audio_offset_sec" to 0.0, "tuning_a4_hz" to 440.0)
    }
}
