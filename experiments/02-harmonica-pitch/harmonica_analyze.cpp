// Experiment 2: runs the harmonica pitch pipeline over a WAV file, frame by frame,
// exactly as the DSP worker would on live input, and writes per-frame JSON.
//
//   harmonica_analyze IN.wav [--key C] [--gate-dbfs -45] [--method yinfast] [--out frames.json]
#include "dsp/bend_classifier.hpp"
#include "dsp/pitch_tracker.hpp"
#include "dsp/richter.hpp"

#include <aubio/aubio.h>
#include <nlohmann/json.hpp>

#include <cstring>
#include <fstream>
#include <iostream>
#include <string>

using namespace f0craft::dsp;
using nlohmann::json;

int main(int argc, char** argv) try {
    if (argc < 2) throw std::runtime_error("usage: harmonica_analyze IN.wav [--key C] [--gate-dbfs -45] [--out frames.json]");
    std::string key = "C", out_path = "frames.json";
    PitchConfig pcfg;
    for (int i = 2; i + 1 < argc; i += 2) {
        if (!std::strcmp(argv[i], "--key")) key = argv[i + 1];
        else if (!std::strcmp(argv[i], "--out")) out_path = argv[i + 1];
        else if (!std::strcmp(argv[i], "--gate-dbfs")) pcfg.gate_dbfs = std::stof(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--method")) pcfg.method = argv[i + 1];
        else throw std::runtime_error(std::string("unknown argument ") + argv[i]);
    }

    // aubio resamples to the requested rate and downmixes to mono.
    aubio_source_t* src = new_aubio_source(argv[1], pcfg.sample_rate, pcfg.hop_size);
    if (!src) throw std::runtime_error(std::string("cannot open ") + argv[1]);
    fvec_t* buf = new_fvec(pcfg.hop_size);

    PitchTracker tracker(pcfg);
    BendClassifier classifier({.hop_sec = double(pcfg.hop_size) / pcfg.sample_rate});
    RichterHarmonica harp(key);
    std::optional<int> prev_hole;

    json f = {{"t", json::array()},     {"rms_db", json::array()}, {"pitched", json::array()},
              {"freq_hz", json::array()}, {"midi", json::array()},  {"confidence", json::array()},
              {"state", json::array()},  {"hole", json::array()},  {"breath", json::array()},
              {"bend", json::array()},   {"cents_offset", json::array()}, {"ambiguous", json::array()}};
    uint_t read = 0;
    do {
        aubio_source_do(src, buf, &read);
        if (read < pcfg.hop_size) break;  // drop the final partial hop
        PitchFrame fr;
        if (!tracker.process(buf->data, fr)) continue;

        const auto state = classifier.push(fr.pitched ? std::optional<double>(fr.midi_float) : std::nullopt);
        std::optional<Resolution> res;
        if (fr.pitched) {
            res = harp.resolve(fr.midi_float, {.prev_hole = prev_hole,
                                               .bending_down = state == PitchState::Bend && classifier.direction() < 0});
            if (res) prev_hole = res->pos.hole;
        }
        // Telemetry state (spec §4.1): a stable pitch on a bent reed is a held bend.
        std::string st = to_string(state);
        if (res && res->pos.bend < 0 && state == PitchState::Stable) st = "bend_hold";

        f["t"].push_back(double(fr.sample_index) / pcfg.sample_rate);
        f["rms_db"].push_back(fr.rms_db);
        f["pitched"].push_back(fr.pitched);
        f["freq_hz"].push_back(fr.pitched ? json(fr.freq_hz) : json(nullptr));
        f["midi"].push_back(fr.pitched ? json(fr.midi_float) : json(nullptr));
        f["confidence"].push_back(fr.confidence);
        f["state"].push_back(st);
        f["hole"].push_back(res ? json(res->pos.hole) : json(nullptr));
        f["breath"].push_back(res ? json(to_string(res->pos.breath)) : json(nullptr));
        f["bend"].push_back(res ? json(res->pos.bend) : json(nullptr));
        f["cents_offset"].push_back(res ? json(res->cents_offset) : json(nullptr));
        f["ambiguous"].push_back(res && res->ambiguous);
    } while (read == pcfg.hop_size);
    del_fvec(buf);
    del_aubio_source(src);

    json doc = {{"input", argv[1]}, {"key", key}, {"sample_rate", pcfg.sample_rate}, {"hop", pcfg.hop_size},
                {"frame", pcfg.frame_size}, {"gate_dbfs", pcfg.gate_dbfs}, {"min_confidence", pcfg.min_confidence},
                {"algorithm", std::string("aubio_") + pcfg.method}, {"frames", f}};
    std::ofstream(out_path) << doc.dump() << '\n';
    std::cerr << "frames=" << f["t"].size() << " -> " << out_path << '\n';
} catch (const std::exception& e) {
    std::cerr << "harmonica_analyze: " << e.what() << '\n';
    return 1;
}
