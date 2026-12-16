// Takes the interface hasn't saved yet. Each stays here until a client says it has stored it, so
// a closed tab, a stopped API or a restarted engine loses nothing. With a folder, they are files
// in it; without one (tests), they last as long as the engine. IPC thread only.
#pragma once

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <string>

namespace f0craft::session {

class TakeBox {
public:
    explicit TakeBox(std::filesystem::path dir = {}) : dir_(std::move(dir)) {
        if (dir_.empty()) return;
        std::filesystem::create_directories(dir_);
        for (const auto& e : std::filesystem::directory_iterator(dir_)) {
            if (e.path().extension() != ".json") continue;
            std::ifstream in(e.path(), std::ios::binary);
            takes_[e.path().stem().string()] = std::string(std::istreambuf_iterator<char>(in), {});
        }
    }

    void add(const std::string& id, const std::string& json) {
        takes_[id] = json;
        if (dir_.empty()) return;
        const auto part = dir_ / (id + ".part");
        std::ofstream out(part, std::ios::binary);
        out << json;
        out.close();
        std::error_code e;
        if (out) std::filesystem::rename(part, file(id), e);
        if (!out || e) std::cerr << "f0craft-rt: could not write a take to " << dir_ << "; keeping it in memory\n";
    }

    // Stored by the API, or refused by it for good: then the file is kept aside, not sent again.
    void done(const std::string& id, bool refused) {
        if (!takes_.erase(id) || dir_.empty()) return;  // only ids of our own takes reach the file system
        std::error_code e;
        if (refused) std::filesystem::rename(file(id), dir_ / (id + ".refused"), e);
        else std::filesystem::remove(file(id), e);
    }

    const std::map<std::string, std::string>& waiting() const { return takes_; }

private:
    std::filesystem::path file(const std::string& id) const { return dir_ / (id + ".json"); }

    std::filesystem::path dir_;
    std::map<std::string, std::string> takes_;
};

}  // namespace f0craft::session
