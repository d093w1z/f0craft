// The Python part fetched from inside the app, for a computer without a terminal: uv, then the source of
// this version and its locked packages, into <data>/helper. The models are a second part. A part counts
// only once its mark is written, so a half one is never used; downloads go on where they broke off.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace f0craft::desk::helper {

struct File { std::string url, sha256; std::int64_t size = 0; };
struct Plan {
    File uv, source;
    std::int64_t packages = 0, models = 0;  // what uv fetches itself (it checks them against the lock), about
    bool known() const { return !uv.url.empty() && !uv.sha256.empty() && !source.url.empty() && !source.sha256.empty(); }
};
Plan pinned();  // this version's

enum class Part { small, models };  // small: import of MIDI and scores, scoring. models: recordings and lessons
std::filesystem::path dir();        // <data>/helper
bool ready(Part p, const std::filesystem::path& at = dir());
std::int64_t size(Part p, const Plan& plan);

using Progress = std::function<void(double, const std::string&)>;  // 0..1, or -1 when it isn't known
using Stop = std::function<bool()>;
// f into `to`, going on from to.part. "" when it is there and its checksum is right, else why not.
std::string fetch(const File& f, const std::filesystem::path& to, const Progress& progress, const Stop& stop);
std::string install(Part p, const Plan& plan, const std::filesystem::path& at, const Progress& progress, const Stop& stop);
// archive (.zip, or .tar.gz under one top folder) into at/into, then removes it. "" when it ended well.
std::string unpack(const std::filesystem::path& at, const std::filesystem::path& archive, const std::string& into, const Stop& stop);
void remove(const std::filesystem::path& at = dir());

std::string sha256(const std::filesystem::path& file);  // hex; "" when it can't be read
std::string size_text(std::int64_t bytes);

// Asks to fetch what an import needs (the models too for a recording), with its size, then shows the
// progress with a cancel button. done(true) once everything asked for is there.
void offer(bool models, std::function<void(bool)> done);

}  // namespace f0craft::desk::helper
