#include "library.hpp"

#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include <cstdlib>
#include <functional>
#include <future>
#include <memory>
#include <stdexcept>

namespace f0craft::desk {

namespace {
using Row = std::function<std::string(int column)>;

void query(const std::filesystem::path& file, const char* sql, const std::string& arg, const std::function<void(const Row&)>& row) {
    sqlite3* raw = nullptr;
    const int opened = sqlite3_open_v2(file.c_str(), &raw, SQLITE_OPEN_READONLY, nullptr);
    const std::unique_ptr<sqlite3, int (*)(sqlite3*)> db(raw, sqlite3_close);
    if (opened != SQLITE_OK) throw std::runtime_error("can't open " + file.string());
    sqlite3_busy_timeout(raw, 2000);  // the server may be writing
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(raw, sql, -1, &st, nullptr) != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(raw));
    const std::unique_ptr<sqlite3_stmt, int (*)(sqlite3_stmt*)> done(st, sqlite3_finalize);
    if (!arg.empty()) sqlite3_bind_text(st, 1, arg.c_str(), -1, SQLITE_TRANSIENT);
    int r;
    while ((r = sqlite3_step(st)) == SQLITE_ROW)
        row([&](int c) {
            const auto* t = reinterpret_cast<const char*>(sqlite3_column_text(st, c));
            return t ? std::string(t, std::size_t(sqlite3_column_bytes(st, c))) : std::string();
        });
    if (r != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(raw));
}
}  // namespace

std::filesystem::path library_file() {
    if (const char* d = std::getenv("F0CRAFT_DATA")) return std::filesystem::path(d) / "f0craft.sqlite";
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home ? home : ".") / ".local/share/f0craft/f0craft.sqlite";
}

std::vector<Entry> songs(const std::filesystem::path& library) {
    std::vector<Entry> out;
    query(library, "SELECT song_id, title, audio_path, artist, source_type, musical_key, bpm FROM songs ORDER BY created_at DESC", "",
          [&](const Row& r) { out.push_back({r(0), r(1), r(2), r(3), r(4), r(5), std::atof(r(6).c_str())}); });
    return out;
}

Song song(const std::filesystem::path& library, const Entry& e, bool curves) {
    Song s{e, {}};
    const auto part = [curves](const std::string& text) {
        const nlohmann::json::parser_callback_t keep = [](int, nlohmann::json::parse_event_t at, nlohmann::json& v) { return at != nlohmann::json::parse_event_t::key || v != "pitch_contour"; };
        return (curves ? nlohmann::json::parse(text) : nlohmann::json::parse(text, keep)).get<umds::Track>();
    };
    query(library, "SELECT document_payload FROM songs WHERE song_id=?", e.id, [&](const Row& r) {
        auto j = nlohmann::json::parse(r(0));
        j["tracks"] = nlohmann::json::array();
        s.doc = j.get<umds::Document>();
    });
    if (s.doc.song_id.empty()) throw std::runtime_error("this song is gone from the library");
    std::vector<std::future<umds::Track>> reading;  // a part is megabytes of JSON: each on its own thread
    query(library, "SELECT umds_payload FROM tracks WHERE song_id=? AND role<>'user_take' AND track_id NOT LIKE 'drill_%' ORDER BY rowid", e.id,
          [&](const Row& r) { reading.push_back(std::async(std::launch::async, [part, x = r(0)] { return part(x); })); });
    for (auto& t : reading) s.doc.tracks.push_back(t.get());
    return s;
}

}  // namespace f0craft::desk
