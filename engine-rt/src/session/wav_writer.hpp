// A take's sound as a 16-bit mono WAV file, written while it is played. The header is brought up to
// date every second, so a file cut off by a crash still plays. Not for the audio thread.
#pragma once

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>

namespace f0craft::session {

class WavWriter {
public:
    WavWriter(std::filesystem::path path, std::uint32_t sample_rate) : path_(std::move(path)), sr_(sample_rate), out_(path_, std::ios::binary) { header(); }

    void write(std::span<const std::int16_t> s) {
        out_.write(reinterpret_cast<const char*>(s.data()), std::streamsize(s.size_bytes()));
        n_ += std::uint32_t(s.size());
        if (n_ - told_ >= sr_) header();
    }
    bool ok() { return bool(out_.flush()); }  // false: the disk is full, or the folder can't be written
    void close() { header(), out_.close(); }
    std::uint32_t samples() const { return n_; }
    const std::filesystem::path& path() const { return path_; }

private:
    void header() {
        struct { char riff[4]; std::uint32_t size; char wave[8]; std::uint32_t fmt; std::uint16_t pcm, channels; std::uint32_t rate, bytes; std::uint16_t frame, bits; char data[4]; std::uint32_t length; }
            h{{'R', 'I', 'F', 'F'}, 36 + 2 * n_, {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '}, 16, 1, 1, sr_, 2 * sr_, 2, 16, {'d', 'a', 't', 'a'}, 2 * n_};
        static_assert(sizeof h == 44);
        out_.seekp(0).write(reinterpret_cast<const char*>(&h), sizeof h);
        out_.seekp(0, std::ios::end);
        out_.flush();
        told_ = n_;
    }

    std::filesystem::path path_;
    std::uint32_t sr_, n_ = 0, told_ = 0;
    std::ofstream out_;
};

}  // namespace f0craft::session
