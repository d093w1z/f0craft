#include "api.hpp"
#include "helper.hpp"
#include "os.hpp"

#include <juce_events/juce_events.h>

#include <cstdlib>
#include <filesystem>
#include <memory>

namespace f0craft::desk {

using nlohmann::json;
namespace fs = std::filesystem;

namespace {
std::string env(const char* name, const std::string& none) { const char* v = std::getenv(name); return v && *v ? v : none; }
fs::path root() {  // a checkout set up with ./f0craft setup, else what was fetched from inside the app
    const fs::path own = env("F0CRAFT_ROOT", F0CRAFT_ROOT);
    std::error_code e;
    return fs::exists(os::python(own / ".venv"), e) || !helper::ready(helper::Part::small) ? own : helper::dir() / "src";
}
}  // namespace

bool Api::helped() { return root() == helper::dir() / "src"; }
void Api::launch() {
    if (child_ <= 0 && can_start())
        if (juce::StreamingSocket s; !s.connect("127.0.0.1", port_, 300)) start();
}
void Api::stop() {
    os::stop(child_);
    child_ = 0;
}

fs::path Api::data() { return os::data(); }
bool Api::elsewhere() { return fs::exists(os::config() / "connection.json"); }
bool Api::can_start() { std::error_code e; return fs::exists(os::python(root() / ".venv"), e) && fs::exists(root() / "api/main.py", e); }
std::string escaped(const std::string& s) { return juce::URL::addEscapeChars(juce::String::fromUTF8(s.c_str()), true).toStdString(); }

Api::Api(bool start_it) : base_("http://127.0.0.1:" + env("F0CRAFT_API_PORT", "8000") + "/api/v1"), port_(std::atoi(env("F0CRAFT_API_PORT", "8000").c_str())) {
    if (start_it) launch();
}
Api::~Api() {
    pool_.removeAllJobs(true, 500);
    stop();
}

void Api::start() {
    const auto dir = root();
    child_ = os::start(os::python(dir / ".venv"), {"-m", "api.main"}, dir);
}

Api::Answer Api::fetch(const std::string& method, const juce::URL& url, const std::string& body) {
    Answer a;
    juce::StringPairArray head;
    auto u = url;
    juce::String headers;
    if (!body.empty()) u = u.withPOSTData(juce::MemoryBlock(body.data(), body.size())), headers = "Content-Type: application/json";
    const bool post = !body.empty() || method == "POST";
    const auto in = u.createInputStream(juce::URL::InputStreamOptions(post ? juce::URL::ParameterHandling::inPostData : juce::URL::ParameterHandling::inAddress)
                                            .withHttpRequestCmd(method).withExtraHeaders(headers).withResponseHeaders(&head).withStatusCode(&a.status)
                                            .withConnectionTimeoutMs(method == "GET" ? 60'000 : 900'000));  // a lesson takes minutes
    if (!in) return a.status = 0, a.error = "The library is not running.", a;
    juce::MemoryBlock got;
    in->readIntoMemoryBlock(got);
    a.bytes.assign(static_cast<const char*>(got.getData()), got.getSize());
    a.body = json::parse(a.bytes, nullptr, false);
    a.away = head.getValue("x-f0craft-away", {}).toStdString();
    if (!a.ok()) a.error = a.body.is_object() && a.body.contains("detail") && a.body["detail"].is_string() ? a.body["detail"].get<std::string>() : "error " + std::to_string(a.status);
    return a;
}
void Api::run(std::function<Answer()> job, Done done) {
    pool_.addJob([job = std::move(job), done = std::move(done)] {
        auto a = std::make_shared<Answer>(job());
        if (done) juce::MessageManager::callAsync([a, done] { done(*a); });
    });
}
void Api::ask(const std::string& method, const std::string& path, json body, Done done) {
    run([this, method, url = juce::URL(juce::String(base_ + path)), b = body.is_null() ? std::string() : body.dump()] { return fetch(method, url, b); }, std::move(done));
}
void Api::upload(const juce::File& f, const std::string& song_id, Done done, const std::string& to) {
    auto url = juce::URL(juce::String(base_ + to)).withFileToUpload("file", f, "application/octet-stream");
    if (!song_id.empty()) url = url.withParameter("song_id", juce::String(song_id));
    run([this, url] { return fetch("POST", url, ""); }, std::move(done));
}

}  // namespace f0craft::desk
