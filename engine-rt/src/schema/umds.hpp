// UMDS v1.0 structs + JSON (spec F0C-SPEC-001 §2). Mirrors core/schema/umds.py.
// Type/shape checking only (nlohmann throws on missing keys or wrong types);
// value-range validation is owned by the Python models.
// Not for use on the real-time thread: these types allocate.
#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace f0craft::umds {

inline constexpr const char* kSchemaVersion = "1.0.0";

struct Metadata {
    std::string title;
    std::optional<std::string> artist;
    double duration_sec = 0.0;
    std::string source_type;
    std::optional<std::string> source_uri;
    int sample_rate = 48000;
    double audio_offset_sec = 0.0;
    double tuning_a4_hz = 440.0;
    std::optional<double> loudness_lufs;
};

struct TempoAlternative { double bpm; double confidence; std::string source; };
struct Tempo { double bpm; double confidence; std::string source; std::vector<TempoAlternative> alternatives; };
struct Key { std::string root, mode; double confidence; std::string source; };
struct TimeSignature { int numerator, denominator; double confidence; std::string source; };

struct GlobalAnalysis {
    std::optional<Tempo> tempo;
    std::optional<Key> key;
    std::optional<TimeSignature> time_signature;
};

struct Section {
    std::string section_id, label;
    double start_sec, end_sec, confidence;
    std::string source;
};

struct Beat {
    double time_sec;
    int beat_number;
    bool is_downbeat;
    double confidence;
    std::string source;
};

struct ChordAlternative { std::string symbol; double confidence; std::string source; };

struct Chord {
    std::string chord_id, symbol, root, quality;
    std::optional<std::string> bass;
    double start_sec, end_sec, confidence;
    std::string source;
    std::vector<ChordAlternative> alternatives;
};

struct ContourPoint { double t_offset_sec, freq_hz, cents; };

struct InstrumentMeta {
    std::string instrument;
    std::optional<int> hole;
    std::optional<std::string> breath;
    std::optional<double> bend_semitones;
    std::optional<std::string> articulation;
    std::optional<int> string;  // fretted strings: 1 = highest
    std::optional<int> fret;
};

struct Note {
    std::string note_id;
    int pitch_midi = 0;
    double cents_offset = 0.0;
    double start_sec = 0.0, duration_sec = 0.0;
    std::optional<int> velocity;
    double confidence = 1.0;
    std::string source;
    std::optional<std::vector<ContourPoint>> pitch_contour;
    std::optional<InstrumentMeta> instrument_meta;
};

struct Track {
    std::string track_id, role, instrument, provenance;
    std::optional<std::string> algorithm;
    std::vector<Section> sections;
    std::vector<Beat> beats;
    std::vector<Chord> chords;
    std::vector<Note> notes;
};

struct Document {
    std::string schema_version = kSchemaVersion;
    std::string generator = "f0craft-rt";
    std::string song_id;
    Metadata metadata;
    GlobalAnalysis global_analysis;
    std::vector<Track> tracks;
};

// --- JSON ------------------------------------------------------------------
// Optionals serialize as null and read back from null or a missing key;
// list fields read back as empty when missing (matches the Pydantic defaults).

namespace detail {
template <class T> void put(nlohmann::json& j, const char* k, const std::optional<T>& v) {
    j[k] = v ? nlohmann::json(*v) : nlohmann::json(nullptr);
}
template <class T> void put(nlohmann::json& j, const char* k, const T& v) { j[k] = v; }

template <class T> void get(const nlohmann::json& j, const char* k, std::optional<T>& v) {
    auto it = j.find(k);
    if (it == j.end() || it->is_null()) v.reset(); else v = it->template get<T>();
}
template <class T> void get(const nlohmann::json& j, const char* k, T& v) { j.at(k).get_to(v); }
template <class T> void get_or(const nlohmann::json& j, const char* k, T& v) {
    if (auto it = j.find(k); it != j.end()) it->get_to(v);
}
}  // namespace detail

#define F0C_PUT(f) detail::put(j, #f, v.f)
#define F0C_GET(f) detail::get(j, #f, v.f)
#define F0C_GET_OR(f) detail::get_or(j, #f, v.f)
#define F0C_JSON(T, PUTS, GETS)                                                   \
    inline void to_json(nlohmann::json& j, const T& v) { j = nlohmann::json::object(); PUTS }  \
    inline void from_json(const nlohmann::json& j, T& v) { GETS }

F0C_JSON(Metadata,
    F0C_PUT(title); F0C_PUT(artist); F0C_PUT(duration_sec); F0C_PUT(source_type); F0C_PUT(source_uri);
    F0C_PUT(sample_rate); F0C_PUT(audio_offset_sec); F0C_PUT(tuning_a4_hz); F0C_PUT(loudness_lufs);,
    F0C_GET(title); F0C_GET(artist); F0C_GET(duration_sec); F0C_GET(source_type); F0C_GET(source_uri);
    F0C_GET(sample_rate); F0C_GET_OR(audio_offset_sec); F0C_GET_OR(tuning_a4_hz); F0C_GET(loudness_lufs);)
F0C_JSON(TempoAlternative, F0C_PUT(bpm); F0C_PUT(confidence); F0C_PUT(source);,
                           F0C_GET(bpm); F0C_GET(confidence); F0C_GET(source);)
F0C_JSON(Tempo, F0C_PUT(bpm); F0C_PUT(confidence); F0C_PUT(source); F0C_PUT(alternatives);,
                F0C_GET(bpm); F0C_GET(confidence); F0C_GET(source); F0C_GET_OR(alternatives);)
F0C_JSON(Key, F0C_PUT(root); F0C_PUT(mode); F0C_PUT(confidence); F0C_PUT(source);,
              F0C_GET(root); F0C_GET(mode); F0C_GET(confidence); F0C_GET(source);)
F0C_JSON(TimeSignature,
    F0C_PUT(numerator); F0C_PUT(denominator); F0C_PUT(confidence); F0C_PUT(source);,
    F0C_GET(numerator); F0C_GET(denominator); F0C_GET(confidence); F0C_GET(source);)
F0C_JSON(GlobalAnalysis, F0C_PUT(tempo); F0C_PUT(key); F0C_PUT(time_signature);,
                         F0C_GET(tempo); F0C_GET(key); F0C_GET(time_signature);)
F0C_JSON(Section,
    F0C_PUT(section_id); F0C_PUT(label); F0C_PUT(start_sec); F0C_PUT(end_sec); F0C_PUT(confidence); F0C_PUT(source);,
    F0C_GET(section_id); F0C_GET(label); F0C_GET(start_sec); F0C_GET(end_sec); F0C_GET(confidence); F0C_GET(source);)
F0C_JSON(Beat,
    F0C_PUT(time_sec); F0C_PUT(beat_number); F0C_PUT(is_downbeat); F0C_PUT(confidence); F0C_PUT(source);,
    F0C_GET(time_sec); F0C_GET(beat_number); F0C_GET(is_downbeat); F0C_GET(confidence); F0C_GET(source);)
F0C_JSON(ChordAlternative, F0C_PUT(symbol); F0C_PUT(confidence); F0C_PUT(source);,
                           F0C_GET(symbol); F0C_GET(confidence); F0C_GET(source);)
F0C_JSON(Chord,
    F0C_PUT(chord_id); F0C_PUT(symbol); F0C_PUT(root); F0C_PUT(quality); F0C_PUT(bass); F0C_PUT(start_sec);
    F0C_PUT(end_sec); F0C_PUT(confidence); F0C_PUT(source); F0C_PUT(alternatives);,
    F0C_GET(chord_id); F0C_GET(symbol); F0C_GET(root); F0C_GET(quality); F0C_GET(bass); F0C_GET(start_sec);
    F0C_GET(end_sec); F0C_GET(confidence); F0C_GET(source); F0C_GET_OR(alternatives);)
F0C_JSON(ContourPoint, F0C_PUT(t_offset_sec); F0C_PUT(freq_hz); F0C_PUT(cents);,
                       F0C_GET(t_offset_sec); F0C_GET(freq_hz); F0C_GET(cents);)
F0C_JSON(InstrumentMeta,
    F0C_PUT(instrument); F0C_PUT(hole); F0C_PUT(breath); F0C_PUT(bend_semitones); F0C_PUT(articulation);
    F0C_PUT(string); F0C_PUT(fret);,
    F0C_GET(instrument); F0C_GET(hole); F0C_GET(breath); F0C_GET(bend_semitones); F0C_GET(articulation);
    F0C_GET(string); F0C_GET(fret);)
F0C_JSON(Note,
    F0C_PUT(note_id); F0C_PUT(pitch_midi); F0C_PUT(cents_offset); F0C_PUT(start_sec); F0C_PUT(duration_sec);
    F0C_PUT(velocity); F0C_PUT(confidence); F0C_PUT(source); F0C_PUT(pitch_contour); F0C_PUT(instrument_meta);,
    F0C_GET(note_id); F0C_GET(pitch_midi); F0C_GET(cents_offset); F0C_GET(start_sec); F0C_GET(duration_sec);
    F0C_GET(velocity); F0C_GET(confidence); F0C_GET(source); F0C_GET(pitch_contour); F0C_GET(instrument_meta);)
F0C_JSON(Track,
    F0C_PUT(track_id); F0C_PUT(role); F0C_PUT(instrument); F0C_PUT(provenance); F0C_PUT(algorithm);
    F0C_PUT(sections); F0C_PUT(beats); F0C_PUT(chords); F0C_PUT(notes);,
    F0C_GET(track_id); F0C_GET(role); F0C_GET(instrument); F0C_GET(provenance); F0C_GET(algorithm);
    F0C_GET_OR(sections); F0C_GET_OR(beats); F0C_GET_OR(chords); F0C_GET_OR(notes);)
F0C_JSON(Document,
    F0C_PUT(schema_version); F0C_PUT(generator); F0C_PUT(song_id); F0C_PUT(metadata);
    F0C_PUT(global_analysis); F0C_PUT(tracks);,
    F0C_GET(schema_version); F0C_GET(generator); F0C_GET(song_id); F0C_GET(metadata);
    F0C_GET_OR(global_analysis); F0C_GET(tracks);)

#undef F0C_JSON
#undef F0C_GET_OR
#undef F0C_GET
#undef F0C_PUT

}  // namespace f0craft::umds
