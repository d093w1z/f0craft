// The live engine inside the Android app (android/): what f0craft_rt.cpp is on the desktop. The app
// sends the same JSON commands and gets the same JSON back as over the WebSocket.
#include "audio/aaudio_engine.hpp"
#include "audio/load_stereo.hpp"
#include "scoring/scorer.hpp"
#include "session/live_session.hpp"

#include <amidi/AMidi.h>
#include <jni.h>
#include <sys/resource.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace f0craft;

namespace {

class Live {
public:
    Live(const std::string& takes, int preset)
        : eng_(preset), session_(eng_, {.takes = takes}, [this](const std::string& json) { say(json); }, audio::load_stereo),
          thread_([this] { loop(); }) {}
    ~Live() {
        stop_ = true;
        thread_.join();
    }

    void post(std::function<void()> f) {  // runs on the session's thread
        std::lock_guard lk(mu_);
        todo_.push_back(std::move(f));
    }
    void command(std::string json) { post([this, j = std::move(json)] { session_.command(j); }); }
    void add_midi(int id, AMidiDevice* d) { post([this, id, d] { eng_.add_midi(id, d); }); }
    void remove_midi(int id) { post([this, id] { eng_.remove_midi(id); }); }

    // Everything said since the last call, one JSON document per line.
    std::string take_messages() {
        asked_ = now();
        std::lock_guard lk(mu_);
        return std::exchange(said_, {});
    }
    std::int64_t heard_at_epoch_us(std::uint64_t s) const { return eng_.heard_at_epoch_us(s); }
    std::string describe() {
        std::lock_guard lk(mu_);
        return about_;
    }

private:
    static std::int64_t now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

    void say(const std::string& json) {
        std::lock_guard lk(mu_);
        said_ += json;
        said_ += '\n';
    }
    void loop() {
        setpriority(PRIO_PROCESS, 0, -8);  // "urgent display": what was heard is waiting to be seen. 0: this thread
        std::int64_t described = 0;
        while (!stop_) {
            std::vector<std::function<void()>> todo;
            {
                std::lock_guard lk(mu_);
                todo.swap(todo_);
            }
            for (const auto& f : todo) f();
            eng_.poll_midi();
            session_.tick(now() - asked_ < 1000);  // no telemetry for a screen that is off
            if (now() - described >= 1000) {
                auto text = eng_.describe();
                std::lock_guard lk(mu_);
                about_ = std::move(text), described = now();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        session_.finish();  // a take in progress goes into the takes folder
    }

    audio::AAudioEngine eng_;
    std::mutex mu_;  // the three below; never near the audio callback
    std::vector<std::function<void()>> todo_;
    std::string said_, about_;
    std::atomic<std::int64_t> asked_{0};
    std::atomic<bool> stop_{false};
    session::LiveSession session_;
    std::thread thread_;
};

// UTF-8 in byte arrays: JNI's own strings use another encoding.
std::string text(JNIEnv* env, jbyteArray a) {
    std::string s(std::size_t(env->GetArrayLength(a)), '\0');
    env->GetByteArrayRegion(a, 0, jsize(s.size()), reinterpret_cast<jbyte*>(s.data()));
    return s;
}
jbyteArray bytes(JNIEnv* env, const std::string& s) {
    jbyteArray a = env->NewByteArray(jsize(s.size()));
    if (a) env->SetByteArrayRegion(a, 0, jsize(s.size()), reinterpret_cast<const jbyte*>(s.data()));
    return a;
}
Live* live(jlong h) { return reinterpret_cast<Live*>(h); }

}  // namespace

extern "C" {

JNIEXPORT jlong JNICALL Java_f0craft_live_Engine_open(JNIEnv* env, jobject, jbyteArray takes, jint preset) try {
    return reinterpret_cast<jlong>(new Live(text(env, takes), preset));
} catch (const std::exception& e) {
    env->ThrowNew(env->FindClass("java/io/IOException"), e.what());
    return 0;
}
JNIEXPORT void JNICALL Java_f0craft_live_Engine_close(JNIEnv*, jobject, jlong h) { delete live(h); }
JNIEXPORT void JNICALL Java_f0craft_live_Engine_command(JNIEnv* env, jobject, jlong h, jbyteArray json) { live(h)->command(text(env, json)); }
JNIEXPORT jbyteArray JNICALL Java_f0craft_live_Engine_messages(JNIEnv* env, jobject, jlong h) { return bytes(env, live(h)->take_messages()); }
JNIEXPORT jbyteArray JNICALL Java_f0craft_live_Engine_describe(JNIEnv* env, jobject, jlong h) { return bytes(env, live(h)->describe()); }
JNIEXPORT jlong JNICALL Java_f0craft_live_Engine_heardAtUs(JNIEnv*, jobject, jlong h, jlong sample) { return live(h)->heard_at_epoch_us(std::uint64_t(sample)); }
JNIEXPORT void JNICALL Java_f0craft_live_Engine_addMidi(JNIEnv* env, jobject, jlong h, jint id, jobject device) {
    if (AMidiDevice* d = nullptr; AMidiDevice_fromJava(env, device, &d) == AMEDIA_OK) live(h)->add_midi(id, d);
}
JNIEXPORT void JNICALL Java_f0craft_live_Engine_removeMidi(JNIEnv*, jobject, jlong h, jint id) { live(h)->remove_midi(id); }
// A take against a part, both UMDS tracks: the same report as the desktop's. {"error": ...} if it can't be scored.
JNIEXPORT jbyteArray JNICALL Java_f0craft_live_Engine_00024Companion_score(JNIEnv* env, jobject, jbyteArray job) {
    return bytes(env, scoring::score_json(text(env, job)));
}

}  // extern "C"
