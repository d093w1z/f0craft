// The list editor: a hole retyped changes the note and keeps its details; an impossible one is refused with a
// reason; CSV, .f0c, MusicXML and the tab text each read back with the same notes.
#include "export.hpp"
#include "listedit.hpp"
#include "music.hpp"
#include "scores.hpp"
#include "portable.hpp"

#include <array>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <fstream>

using namespace f0craft;
using namespace f0craft::desk;

static umds::Note note(int pitch, double beat, double beats) {
    umds::Note n;
    n.note_id = "n" + std::to_string(pitch) + "_" + std::to_string(int(beat * 4));
    n.pitch_midi = pitch, n.start_sec = beat * .5, n.duration_sec = beats * .5, n.confidence = .8, n.source = "mic";
    n.cents_offset = 12.5, n.velocity = 90;
    return n;
}

int main() {
    auto n = note(60, 0, 1);
    n.pitch_contour = std::vector<umds::ContourPoint>{{0, 261.6, 0}};
    const auto r = retype(n, "harmonica", "C", "-4");
    assert(r.ok && r.note.pitch_midi != 60);
    assert(harp_tab(r.note.pitch_midi, "C") == std::string("\xE2\x88\x92" "4"));
    assert(r.note.confidence == .8 && r.note.source == "mic" && r.note.cents_offset == 12.5 && r.note.pitch_contour);
    assert(retype(n, "harmonica", "C", "4").note.pitch_midi != r.note.pitch_midi);
    const auto bad = retype(n, "harmonica", "C", "1'");
    assert(!bad.ok && !bad.why.empty() && bad.note.pitch_midi == 60);
    assert(!retype(n, "harmonica", "C", "11").ok);
    assert(retype(n, "guitar", "C", "3:5").note.pitch_midi == 55 + 5);
    assert(!retype(n, "guitar", "C", "3:40").ok && !retype(n, "guitar", "C", "7:1").ok && !retype(n, "guitar", "C", "x").ok);
    assert(retype(n, "voice", "C", "D4").note.pitch_midi == 62 && !retype(n, "voice", "C", "H9").ok);
    assert(set_length(n, .25).note.duration_sec == .25 && !set_length(n, 0).ok);

    std::vector<umds::Note> notes{note(60, 0, 1), note(64, 1, 1), note(67, 2, .5), note(72, 3, 1)};
    notes[1].velocity.reset();
    notes[2].pitch_contour = std::vector<umds::ContourPoint>{{0, 392, 0}, {.1, 393, 4}};
    const auto same = [&](const std::vector<umds::Note>& g, bool all) {
        assert(g.size() == notes.size());
        for (std::size_t i = 0; i < g.size(); ++i) {
            assert(g[i].note_id == notes[i].note_id && g[i].pitch_midi == notes[i].pitch_midi && g[i].velocity == notes[i].velocity);
            assert(std::abs(g[i].start_sec - notes[i].start_sec) < 1e-9 && std::abs(g[i].duration_sec - notes[i].duration_sec) < 1e-9);
            assert(g[i].confidence == notes[i].confidence && g[i].source == notes[i].source && g[i].cents_offset == notes[i].cents_offset);
            if (all) assert(g[i].pitch_contour.has_value() == notes[i].pitch_contour.has_value());
        }
    };
    same(notes_from_csv(notes_csv(notes)), false);
    same(notes_from_f0c(notes_f0c(notes)), true);

    ScoreOptions o;
    const auto x = score_of(notes, o);
    const std::string dir = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp") + "/f0craft-tablist-test";
    std::filesystem::create_directories(dir);
    std::ofstream(dir + "/a.musicxml") << x.text;
    assert(python_in(F0CRAFT_ROOT, "import sys\n"
        "from core.musicxml_file import document_from_musicxml\n"
        "d = document_from_musicxml(sys.argv[1])\n"
        "[print(n.pitch_midi, n.start_sec, n.duration_sec) for t in d.tracks for n in t.notes]", {dir + "/a.musicxml"}, dir + "/out.txt") == 0);
    std::ifstream in(dir + "/out.txt");
    std::size_t k = 0;
    for (double p, a, b; in >> p >> a >> b; ++k)
        assert(p == notes[k].pitch_midi && std::abs(a - notes[k].start_sec) < 1e-3 && std::abs(b - notes[k].duration_sec) < 1e-3);
    assert(k == notes.size());

    // the list's edits go through the roll's: the sheet the roll draws has them, with their named steps
    {
        Draft d;
        for (const auto& x : notes) d.notes.push_back(std::make_shared<const umds::Note>(x));
        auto sheet = part_sheet(d);
        const auto id = notes[1].note_id;
        auto s = list_retype(*sheet->now(), id, "harmonica", "C", "-4");
        assert(s.ok);
        sheet->change(s.next, s.what);
        s = list_length(*sheet->now(), id, .75);
        assert(s.ok);
        sheet->change(s.next, s.what);
        assert(!list_retype(*sheet->now(), id, "harmonica", "C", "1'").ok && !list_length(*sheet->now(), id, -1).ok);
        const auto by_roll = with_notes(d, {id}, [&](umds::Note& x) { x.pitch_midi = r.note.pitch_midi, x.duration_sec = .75; });
        const auto& now = sheet->now()->notes;
        assert(now.size() == notes.size());
        for (std::size_t i = 0; i < now.size(); ++i) {
            assert(now[i]->note_id == by_roll.notes[i]->note_id && now[i]->pitch_midi == by_roll.notes[i]->pitch_midi);
            assert(now[i]->duration_sec == by_roll.notes[i]->duration_sec && now[i]->source == by_roll.notes[i]->source);
        }
        assert(now[1]->pitch_midi == r.note.pitch_midi && now[1]->duration_sec == .75 && now[0].get() == sheet->now()->notes[0].get());
        assert((sheet->undo_steps() == std::vector<std::string>{"Change a length", "Retype a note"}));
        s = list_remove(*sheet->now(), id);
        assert(s.ok);
        sheet->change(s.next, s.what);
        assert(sheet->now()->notes.size() == notes.size() - 1);
        sheet->back(1);
        assert(sheet->now()->notes.size() == notes.size() && cell_of(sheet->now()->notes[1]->pitch_midi, "harmonica", "C") == "\xE2\x88\x92" "4");
        assert(cell_of(62, "voice", "C") == "D4");
    }

    // each format of the export, written and read back
    ScoreOptions eo;
    same(notes_from_csv(notes_text(notes, ExportJob::csv, eo)), false);
    same(notes_from_f0c(notes_text(notes, ExportJob::f0c, eo)), true);
    {
        const auto file = juce::File(dir).getChildFile("a.mid");
        file.deleteFile();
        {
            juce::FileOutputStream out(file);
            assert(out.openedOk() && notes_midi(notes, 120).writeTo(out));
        }
        juce::FileInputStream in(file);
        juce::MidiFile mf;
        assert(mf.readFrom(in));
        mf.convertTimestampTicksToSeconds();
        std::vector<std::array<double, 3>> got;
        for (int t = 0; t < mf.getNumTracks(); ++t)
            for (const auto* e : *mf.getTrack(t))
                if (e->message.isNoteOn()) got.push_back({double(e->message.getNoteNumber()), e->message.getTimeStamp(), e->noteOffObject->message.getTimeStamp() - e->message.getTimeStamp()});
        assert(got.size() == notes.size());
        for (std::size_t i = 0; i < got.size(); ++i)
            assert(got[i][0] == notes[i].pitch_midi && std::abs(got[i][1] - notes[i].start_sec) < 1e-3 && std::abs(got[i][2] - notes[i].duration_sec) < 1e-3);
    }
    assert(notes_text(notes, ExportJob::musicxml, eo) == x.text);
    const auto names = notes_text(notes, ExportJob::note_names, eo);
    for (const auto& m : notes) assert(names.find(note_name(m.pitch_midi)) != std::string::npos);

    // the tab text: each note's hole, in order
    o.kind = ScoreOptions::harmonica_tab;
    const auto t = score_of(notes, o);
    assert(t.unplayable == 0 && notes_text(notes, ExportJob::harmonica_tab, eo) == t.text);
    std::size_t at = 0;
    for (const auto& m : notes) {
        const auto h = harp_tab(m.pitch_midi, "C");
        assert(h);
        at = t.text.find(*h, at);
        assert(at != std::string::npos);
        at += h->size();
    }
}
