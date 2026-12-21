// A clip's sound, or the stretch of it in the loop, taken apart by the server as a job: each instrument on an
// audio track of its own, or the notes heard in each on a MIDI track, from the beat where the stretch starts.
#pragma once

#include "api.hpp"
#include "project.hpp"

namespace f0craft::desk {

// What of the server this asks; the tests' is a pretend one.
struct Server {
    std::function<void(const juce::File& wav, Api::Done)> send;  // POST /stems: {"job_id"}
    std::function<void(const std::string& method, const std::string& path, Api::Done)> ask;
};

// Message thread only. Several jobs at once: the server takes them one after another.
class Separating : juce::Timer {
public:
    enum Into { parts, midi };
    struct Job {
        int key = 0;
        Into into = parts;
        te::EditItemID clip;
        juce::String name;   // of the clip
        double beat = 0;     // where the stretch starts
        double from = 0, to = 0;  // the stretch, in the edit's seconds when it was asked
        std::string id;      // the server's; empty while the sound uploads
        std::string state = "queued";
        double progress = 0;  // 0 to 1
        juce::File folder;    // the stretch and the stems, until they are in the project
        int fetching = 0;     // stems still coming
    };
    Separating(Project& p, Server s);
    ~Separating() override;  // what is still running is cancelled

    // Why not, or empty: then the stretch [from, to] of `c` (edit seconds) is on its way.
    juce::String add(te::Clip& c, Into into, double from, double to);
    void cancel(int key);  // nothing of it lands
    void poll();           // the jobs' progress; every second by itself
    const std::vector<Job>& jobs() const { return jobs_; }
    const Job* of(const te::Clip& c) const;  // the first job on that clip
    std::function<void(const juce::String&)> on_message;  // landed, or why not
    std::function<void()> on_change;

private:
    Job* find(int key);
    void finish(int key, const juce::String& message);  // gone, with its files
    void results(int key, const Api::Answer& a);
    void land(Job& j, const nlohmann::json& tracks, const juce::Array<juce::File>& stems);
    void timerCallback() override { poll(); }
    Project& p_;
    Server s_;
    std::vector<Job> jobs_;
    int next_ = 1;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace f0craft::desk
