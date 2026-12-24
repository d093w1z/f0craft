// Overblows, overdraws and the 12-hole chromatic: every note, there and back, in all twelve keys; and the engine,
// the API and the desktop write the same tab for it in each layout.
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include "dsp/richter.hpp"
#include "music.hpp"
#include "portable.hpp"

using namespace f0craft::dsp;
using f0craft::desk::harp_tab;

namespace {
std::string plain_minus(std::string s) {  // the desktop writes a draw with U+2212, the engine and the API with '-'
    for (std::size_t i; (i = s.find("\xE2\x88\x92")) != std::string::npos;) s.replace(i, 3, "-");
    return s;
}
}  // namespace

int main() {
    const char* keys[] = {"C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    // Every pitch in every key and layout: the engine's tab and the desktop's, for the API to check against its own.
    const std::string dir = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp") + "/f0craft-harps-test";
    std::filesystem::create_directories(dir);
    {
        std::ofstream out(dir + "/tabs.txt");
        for (const char* k : keys)
            for (const char* name : {"richter", "overblow", "chromatic"}) {
                const auto layout = *layout_of(name);
                const Harp harp(k, layout);
                for (int midi = 40; midi <= 110; ++midi) {
                    const auto r = harp.resolve(midi);
                    const std::string engine = r ? tab_text(r->pos, layout) : "none";
                    if (r) assert(r->pos.midi == midi && r->cents_offset == 0);
                    assert(plain_minus(harp_tab(midi, k, name).value_or("none")) == engine);  // the desktop's
                    out << k << ' ' << name << ' ' << midi << ' ' << engine << '\n';
                }
            }
        // The default is the plain Richter, in the engine and on the desktop.
        for (const char* k : keys) {
            const Harp harp(k);
            const RichterHarmonica plain(k);
            assert(harp.layout() == Layout::Richter);
            for (int midi = 40; midi <= 110; ++midi) {
                const auto a = harp.resolve(midi), b = plain.resolve(midi);
                assert(a.has_value() == b.has_value());
                if (a) assert(a->pos.hole == b->pos.hole && a->pos.breath == b->pos.breath && a->pos.bend == b->pos.bend);
                assert(harp_tab(midi, k) == harp_tab(midi, k, "richter"));
            }
        }
        assert(!layout_of("diatonic") && tab_text({4, Breath::Blow, 1, 0}, Layout::Overblow) == "4o"
               && tab_text({4, Breath::Draw, 1, 0}, Layout::Chromatic) == "-4+" && tab_text({3, Breath::Draw, -2, 0}, Layout::Richter) == "-3''");
    }
    assert(python_in(F0CRAFT_ROOT, "import sys\n"
        "from core import instruments\n"
        "bad = []\n"
        "for line in open(sys.argv[1]):\n"
        "    key, layout, midi, tab = line.split()\n"
        "    inst = instruments.get('harmonica', key, layout)\n"
        "    api = (inst.tokens(int(midi)) or ['none'])[0]\n"
        "    if api != tab: bad.append(line.strip() + ' api ' + api)\n"
        "    elif tab != 'none': assert inst.verify(tab, int(midi)) is None and inst.sounds(inst.meta(tab)) == int(midi)\n"
        "    if layout == 'richter': assert instruments.get('harmonica', key).tokens(int(midi)) == inst.tokens(int(midi))\n"
        "d = instruments.get('harmonica', 'C')\n"
        "assert d.harp == 'richter' and d.name == 'harmonica_diatonic_C' and d.range == (60, 96)\n"
        "assert d.label == '10-hole diatonic harmonica in C' and not d.playable(75)\n"
        "assert instruments.get('harmonica', 'C', 'chromatic').name == 'harmonica_chromatic_C'\n"
        "print('\\n'.join(bad[:20])); sys.exit(1 if bad else 0)\n", {dir + "/tabs.txt"}) == 0);
    for (const char* k : keys) {
        RichterHarmonica plain(k), over(k, true);
        // The old layout gives what it gave: no overblows, 32 positions.
        assert(plain.size() == 32);
        for (std::size_t i = 0; i < plain.size(); ++i) assert(plain[i].bend <= 0);
        // Overblows add eight notes; the others stay as they were.
        assert(over.size() == 40);
        int ups = 0;
        for (std::size_t i = 0; i < over.size(); ++i) {
            const auto& p = over[i];
            assert(over.midi_of(p.hole, p.breath, p.bend) == p.midi);  // there
            auto r = over.resolve(p.midi);                              // and back
            assert(r && r->pos.midi == p.midi);
            if (p.bend > 0) {
                ++ups;
                assert(p.hole != 2 && p.hole != 3);
                assert(!plain.midi_of(p.hole, p.breath, p.bend));
            } else {
                assert(plain.midi_of(p.hole, p.breath, p.bend) == p.midi);
            }
        }
        assert(ups == 8);
        const int off = over.key_offset();
        assert(over.midi_of(4, Breath::Blow, 1) == 75 + off);   // hole 4 overblow
        assert(over.midi_of(1, Breath::Blow, 1) == 63 + off);
        assert(over.midi_of(6, Breath::Blow, 1) == 82 + off);
        assert(over.midi_of(7, Breath::Draw, 1) == 85 + off);   // hole 7 overdraw
        assert(over.midi_of(10, Breath::Draw, 1) == 97 + off);
        assert(!over.midi_of(2, Breath::Blow, 1) && !over.midi_of(4, Breath::Draw, 1));

        ChromaticHarmonica ch(k);
        std::set<int> notes;
        for (std::size_t i = 0; i < ch.size(); ++i) {
            const auto& p = ch[i];
            assert(ch.midi_of(p.hole, p.breath, p.slide) == p.midi);
            auto r = ch.resolve(p.midi);
            assert(r && r->midi == p.midi);
            assert(ch.midi_of(r->hole, r->breath, r->slide) == p.midi);
            notes.insert(p.midi);
        }
        assert(!ch.resolve(40) && !ch.resolve(100 + off));
        // Slide in is a semitone above slide out.
        for (int h = 1; h <= 12; ++h)
            for (auto b : {Breath::Blow, Breath::Draw}) assert(*ch.midi_of(h, b, true) == *ch.midi_of(h, b, false) + 1);
        assert(ch.midi_of(1, Breath::Blow, false) == 60 + off && ch.midi_of(12, Breath::Draw, true) == 96 + off);
        // Every semitone from the lowest to the highest note is playable.
        for (int m = *notes.begin(); m <= *notes.rbegin(); ++m) assert(ch.resolve(m));
    }
    return 0;
}
