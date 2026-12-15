// Runs the chord tracker over a WAV file as the DSP worker would on live input, and prints JSON:
// the take's chords, and the live label per frame.
//
//   chord_analyze IN.wav [--gate-dbfs -50]
#include "dsp/chord_tracker.hpp"

#include <aubio/aubio.h>
#include <nlohmann/json.hpp>

#include <cstring>
#include <iostream>

using namespace f0craft::dsp;
using nlohmann::json;

int main(int argc, char** argv) try {
    ChordConfig cfg;
    if (argc == 4 && !std::strcmp(argv[2], "--gate-dbfs")) cfg.gate_dbfs = std::stof(argv[3]);
    else if (argc != 2) throw std::runtime_error("usage: chord_analyze IN.wav [--gate-dbfs -50]");
    aubio_source_t* src = new_aubio_source(argv[1], cfg.sample_rate, 256);  // resampled, mono
    if (!src) throw std::runtime_error(std::string("cannot open ") + argv[1]);
    fvec_t* buf = new_fvec(256);
    ChordTracker tracker(cfg);
    LiveChord live;
    std::vector<ChordFrame> frames;
    json labels = json::array(), chroma = json::array();
    uint_t read = 0;
    do {
        aubio_source_do(src, buf, &read);
        ChordFrame f;
        for (uint_t i = 0; i < read; ++i)
            if (tracker.process(buf->data[i], f)) {
                live.push(f);
                frames.push_back(f);
                // Known once the frame's last sample is in, half a frame after its centre.
                labels.push_back({double(f.sample_index + ChordTracker::kFrame / 2) / cfg.sample_rate,
                                  chord_symbol(live.chord()), live.confidence()});
                chroma.push_back(tracker.chroma());
            }
    } while (read == 256);
    json chords = json::array();
    const double sr = cfg.sample_rate;
    for (const auto& s : chord_spans(frames))
        chords.push_back({{"symbol", chord_symbol(s.chord)}, {"start", double(s.start) / sr}, {"end", double(s.end) / sr},
                          {"confidence", s.confidence}, {"alternative", chord_symbol(s.alternative)}});
    std::cout << json{{"chords", chords}, {"live", labels}, {"chroma", chroma}} << "\n";
    del_fvec(buf);
    del_aubio_source(src);
} catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
}
