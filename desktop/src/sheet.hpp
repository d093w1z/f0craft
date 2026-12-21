// What the piano roll edits, behind one face: a part of the library (a draft with its own history, saved
// by the roll) or a MIDI clip of a project (its notes in the Edit, the Edit's undo). Message thread only.
#pragma once

#include "music.hpp"

#include <tracktion_engine/tracktion_engine.h>

namespace f0craft::desk {

namespace te = tracktion;

struct Draft { Notes notes; std::vector<umds::Chord> chords; std::vector<umds::Section> sections; };

class Sheet {
public:
    virtual ~Sheet() = default;
    virtual std::shared_ptr<const Draft> now() = 0;  // notes sorted by start
    // One step of the history, from now. Notes kept as they are (the same pointer) are not touched.
    virtual void change(Draft next, const std::string& what) = 0;
    virtual void back(int k) = 0;
    virtual void forward(int k) = 0;
    virtual std::vector<std::string> undo_steps() const = 0;  // the nearest first
    virtual std::vector<std::string> redo_steps() const = 0;
    virtual bool can_undo() const = 0;
    virtual bool can_redo() const = 0;
    virtual Notes others() { return {}; }  // the notes of the track's other clips
};

std::unique_ptr<Sheet> part_sheet(Draft d);
// Times in song seconds at `bpm`, the song's own; no chords or sections.
std::unique_ptr<Sheet> clip_sheet(te::MidiClip& c, double bpm);

}  // namespace f0craft::desk
