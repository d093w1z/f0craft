// Runs the engine's single-note path over a WAV file, set up for an instrument as f0craft-rt
// sets it up, and prints JSON: the take it would make, and per frame the
// pitch and whether it was above the level gate.
//
//   pitch_analyze IN.wav guitar|voice|melodic
#include "dsp/pitch_tracker.hpp"
#include "session/session_take.hpp"

#include <aubio/aubio.h>
#include <nlohmann/json.hpp>

#include <iostream>

using namespace f0craft;
using nlohmann::json;

int main(int argc, char** argv) try {
    if (argc != 3) throw std::runtime_error("usage: pitch_analyze IN.wav guitar|voice|melodic");
    const auto cfg = dsp::pitch_config(argv[2], 48000);
    aubio_source_t* src = new_aubio_source(argv[1], cfg.sample_rate, cfg.hop_size);  // resampled, mono
    if (!src) throw std::runtime_error(std::string("cannot open ") + argv[1]);
    fvec_t* buf = new_fvec(cfg.hop_size);
    dsp::PitchTracker tracker(cfg);
    std::vector<session::HarpFrame> frames;
    json t = json::array(), midi = json::array(), loud = json::array();
    uint_t read = 0;
    for (aubio_source_do(src, buf, &read); read == cfg.hop_size; aubio_source_do(src, buf, &read)) {
        dsp::PitchFrame fr;
        if (!tracker.process(buf->data, fr)) continue;
        frames.push_back({.sample = fr.sample_index, .rms_db = fr.rms_db, .freq_hz = fr.freq_hz, .midi_float = fr.midi_float,
                          .confidence = fr.confidence, .pitched = fr.pitched, .bands_db = fr.bands_db});
        t.push_back(double(fr.sample_index) / cfg.sample_rate);
        loud.push_back(fr.rms_db >= cfg.gate_dbfs);
        midi.push_back(fr.pitched ? json(fr.midi_float) : json(nullptr));
    }
    const session::Timeline tl{.sample_rate = cfg.sample_rate};
    const umds::Track take = std::string_view(argv[2]) == "voice" ? session::sung_take(frames, tl, argv[2]) : session::pitched_take(frames, tl, argv[2]);
    std::cout << json{{"take", take}, {"t", t}, {"midi", midi}, {"loud", loud}} << "\n";
    del_fvec(buf);
    del_aubio_source(src);
} catch (const std::exception& e) {
    std::cerr << "pitch_analyze: " << e.what() << "\n";
    return 1;
}
