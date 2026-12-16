// An audio file as interleaved stereo at the given rate. Throws if it can't be read.
// With the bundled aubio (Android): WAV files already at that rate only.
#pragma once

#include <aubio/aubio.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace f0craft::audio {

inline std::vector<float> load_stereo(const std::string& path, std::uint32_t sample_rate) {
    aubio_source_t* src = new_aubio_source(path.c_str(), sample_rate, 1024);
    if (!src) throw std::runtime_error("cannot open " + path);
    const auto ch = aubio_source_get_channels(src);
    fmat_t* buf = new_fmat(ch, 1024);
    std::vector<float> out;
    uint_t read = 0;
    do {
        aubio_source_do_multi(src, buf, &read);
        for (uint_t i = 0; i < read; ++i) {
            out.push_back(buf->data[0][i]);
            out.push_back(buf->data[ch > 1 ? 1 : 0][i]);
        }
    } while (read == 1024);
    del_fmat(buf);
    del_aubio_source(src);
    return out;
}

}  // namespace f0craft::audio
