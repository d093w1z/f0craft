// The server beside the application (f0craft-api on this computer): it writes the library, analyses
// recordings, scores takes and asks the coach. Songs are opened without it (library.hpp).
#pragma once

#include <nlohmann/json.hpp>

#include <juce_core/juce_core.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace f0craft::desk {

class Api {
public:
    // status: the server's answer; 0 = it didn't answer. away: why a server elsewhere is shown from copies.
    struct Answer { int status = 0; nlohmann::json body; std::string bytes, error, away; bool ok() const { return status >= 200 && status < 300; } };
    using Done = std::function<void(const Answer&)>;  // on the message thread

    explicit Api(bool start_it);
    ~Api();

    void get(const std::string& path, Done done) { ask("GET", path, nullptr, std::move(done)); }
    void ask(const std::string& method, const std::string& path, nlohmann::json body, Done done);
    void upload(const juce::File& f, const std::string& song_id, Done done, const std::string& to = "/songs/import");

    static std::filesystem::path data();  // the folder the library is in
    static bool elsewhere();              // the library is on a server of the user's
    static bool can_start();              // there is a server on this computer to start
    static bool helped();                 // it is the one fetched from inside the app (helper.hpp)
    void launch();                        // starts it, if it can and nothing answers
    void stop();                          // the one started here

private:
    Answer fetch(const std::string& method, const juce::URL& url, const std::string& body);
    void run(std::function<Answer()> job, Done done);
    void start();
    const std::string base_;
    const int port_;
    std::intptr_t child_ = 0;  // the server, if it was started here
    juce::ThreadPool pool_{juce::ThreadPoolOptions{}.withNumberOfThreads(6)};
};

std::string escaped(const std::string& s);  // for a query

}  // namespace f0craft::desk
