#include "helper.hpp"
#include "os.hpp"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <cstdlib>
#include <fstream>

// Set for each release (desktop/CMakeLists.txt): without them there is nothing to offer.
#ifndef F0CRAFT_UV_URL
#define F0CRAFT_UV_URL ""
#define F0CRAFT_UV_SHA256 ""
#define F0CRAFT_UV_SIZE 0
#define F0CRAFT_SOURCE_URL ""
#define F0CRAFT_SOURCE_SHA256 ""
#define F0CRAFT_SOURCE_SIZE 0
#endif

namespace f0craft::desk::helper {

namespace fs = std::filesystem;

namespace {
fs::path mark(Part p, const fs::path& at) { return at / (p == Part::small ? "small.ready" : "models.ready"); }
std::string quoted(const fs::path& p) { return "'" + juce::String(p.string()).replace("'", "'\\''").toStdString() + "'"; }

// A shell line in the helper's folder, its output into log.txt. "" when it ended well.
std::string run(const fs::path& at, const std::string& line, const Stop& stop) {
    juce::ChildProcess p;
    if (!p.start(juce::StringArray{"/bin/sh", "-c", juce::String("cd " + quoted(at) + " && { " + line + "; } >> log.txt 2>&1")}, 0)) return "Could not start the installer.";
    while (p.isRunning()) {
        if (stop && stop()) return p.kill(), "Stopped.";
        juce::Thread::sleep(100);
    }
    return p.getExitCode() == 0 ? "" : "The installer stopped with an error. " + (at / "log.txt").string() + " says why.";
}
// A zip without a shell (Windows has none): its one top folder, if it has one, becomes `into`.
std::string unzip(const fs::path& at, const fs::path& zip, const std::string& into) {
    std::error_code x;
    const auto fresh = at / (into + ".new");
    fs::remove_all(fresh, x), fs::create_directories(fresh, x);
    juce::ZipFile z{juce::File(juce::String(zip.string()))};
    if (z.getNumEntries() == 0 || !z.uncompressTo(juce::File(juce::String(fresh.string())), true).wasOk()) return "Could not unpack " + zip.string() + ".";
    auto from = fresh;
    if (auto it = fs::directory_iterator(fresh, x); it != fs::directory_iterator() && it->is_directory() && std::next(it) == fs::directory_iterator()) from = it->path();
    fs::rename(from, at / into, x);
    if (from != fresh) fs::remove_all(fresh, x);
    return x ? "Could not write " + (at / into).string() + "." : "";
}
}  // namespace

std::string unpack(const fs::path& at, const fs::path& archive, const std::string& into, const Stop& stop) {
    const auto e = archive.extension() == ".zip"
                       ? unzip(at, archive, into)
                       : run(at, "rm -rf " + into + ".new && mkdir " + into + ".new && tar -xzf " + quoted(archive) + " -C " + into + ".new --strip-components=1 && mv " + into + ".new " + into, stop);
    if (e.empty()) { std::error_code x; fs::remove(archive, x); }
    return e;
}

namespace {
const char* const kUv = "export UV_CACHE_DIR=\"$PWD/cache\" UV_PYTHON_INSTALL_DIR=\"$PWD/python\" && cd src && ";

// SHA-256 (FIPS 180-4)
struct Sha {
    std::array<std::uint32_t, 8> h{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    unsigned char block[64]{};
    std::size_t used = 0;
    std::uint64_t bits = 0;
    static std::uint32_t rot(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void round() {
        static constexpr std::uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i) w[i] = std::uint32_t(block[4 * i]) << 24 | std::uint32_t(block[4 * i + 1]) << 16 | std::uint32_t(block[4 * i + 2]) << 8 | block[4 * i + 3];
        for (int i = 16; i < 64; ++i)
            w[i] = w[i - 16] + (rot(w[i - 15], 7) ^ rot(w[i - 15], 18) ^ (w[i - 15] >> 3)) + w[i - 7] + (rot(w[i - 2], 17) ^ rot(w[i - 2], 19) ^ (w[i - 2] >> 10));
        auto [a, b, c, d, e, f, g, x] = h;
        for (int i = 0; i < 64; ++i) {
            const auto t1 = x + (rot(e, 6) ^ rot(e, 11) ^ rot(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            const auto t2 = (rot(a, 2) ^ rot(a, 13) ^ rot(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            x = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
        }
        const std::uint32_t got[8] = {a, b, c, d, e, f, g, x};
        for (int i = 0; i < 8; ++i) h[i] += got[i];
    }
    void add(const unsigned char* p, std::size_t n) {
        bits += std::uint64_t(n) * 8;
        for (std::size_t i = 0; i < n; ++i) if (block[used++] = p[i]; used == 64) round(), used = 0;
    }
    std::string hex() {
        const auto total = bits;
        const unsigned char one = 0x80, zero = 0;
        add(&one, 1);
        while (used != 56) add(&zero, 1);
        for (int i = 7; i >= 0; --i) block[used++] = static_cast<unsigned char>(total >> (8 * i));
        round();
        std::string s;
        for (const auto v : h) s += juce::String::toHexString(static_cast<int>(v)).paddedLeft('0', 8).toStdString();
        return s;
    }
};
}  // namespace

Plan pinned() {
    return {{F0CRAFT_UV_URL, F0CRAFT_UV_SHA256, F0CRAFT_UV_SIZE}, {F0CRAFT_SOURCE_URL, F0CRAFT_SOURCE_SHA256, F0CRAFT_SOURCE_SIZE}, 250'000'000, 4'500'000'000};
}
fs::path dir() { return os::data() / "helper"; }
bool ready(Part p, const fs::path& at) { std::error_code e; return fs::exists(mark(p, at), e) && (p == Part::models || fs::exists(os::python(at / "src/.venv"), e)); }
std::int64_t size(Part p, const Plan& plan) { return p == Part::small ? plan.uv.size + plan.source.size + plan.packages : plan.models; }
void remove(const fs::path& at) { std::error_code e; fs::remove_all(at, e); }

std::string sha256(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    Sha s;
    std::array<char, 1 << 16> buf;
    while (in.read(buf.data(), buf.size()) || in.gcount() > 0) s.add(reinterpret_cast<const unsigned char*>(buf.data()), static_cast<std::size_t>(in.gcount()));
    return s.hex();
}
std::string size_text(std::int64_t b) {
    if (b >= 1'000'000'000) return juce::String(double(b) / 1e9, 1).toStdString() + " GB";
    return std::to_string(std::max<std::int64_t>(1, (b + 500'000) / 1'000'000)) + " MB";
}

std::string fetch(const File& f, const fs::path& to, const Progress& progress, const Stop& stop) {
    std::error_code e;
    if (fs::exists(to, e)) return {};
    fs::create_directories(to.parent_path(), e);
    const auto part = fs::path(to) += ".part";
    std::int64_t have = fs::exists(part, e) ? static_cast<std::int64_t>(fs::file_size(part, e)) : 0;
    if (have > f.size) fs::remove(part, e), have = 0;
    if (have < f.size) {
        int status = 0;
        const auto in = juce::URL(juce::String(f.url)).createInputStream(juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                                                                             .withExtraHeaders(have ? "Range: bytes=" + juce::String(have) + "-" : juce::String())
                                                                             .withStatusCode(&status).withConnectionTimeoutMs(10'000));
        if (!in || (status != 200 && status != 206)) return "Could not reach the download" + (status ? " (error " + std::to_string(status) + ")." : std::string("."));
        if (status == 200) have = 0;  // it sends all of it again
        std::ofstream out(part, std::ios::binary | (have ? std::ios::app : std::ios::trunc));
        std::array<char, 1 << 16> buf;
        while (have < f.size) {
            if (stop && stop()) return "Stopped.";
            const int n = in->read(buf.data(), static_cast<int>(std::min<std::int64_t>(buf.size(), f.size - have)));
            if (n <= 0) break;
            out.write(buf.data(), n), have += n;
            if (progress) progress(double(have) / double(f.size), size_text(have) + " of " + size_text(f.size));
        }
        if (!out.flush()) return "Could not write " + part.string() + ".";
        if (have < f.size) return "The download broke off. It goes on from there next time.";
    }
    if (sha256(part) != juce::String(f.sha256).toLowerCase().toStdString()) {
        fs::remove(part, e);
        return "The download was not the file expected, so it was not used.";
    }
    fs::rename(part, to, e);
    return e ? "Could not write " + to.string() + "." : "";
}

std::string install(Part p, const Plan& plan, const fs::path& at, const Progress& progress, const Stop& stop) {
    std::error_code x;
    fs::create_directories(at, x);
    const auto said = [&](const std::string& what) { return [&progress, what](double v, const std::string& s) { if (progress) progress(v, what + ", " + s); }; };
    if (p == Part::small) {
        if (!fs::exists(at / (juce::String(plan.uv.url).endsWithIgnoreCase(".zip") ? "uv/uv.exe" : "uv/uv"), x)) {
            const auto file = at / (juce::String(plan.uv.url).endsWithIgnoreCase(".zip") ? "downloads/uv.zip" : "downloads/uv.tar.gz");
            if (auto e = fetch(plan.uv, file, said("Fetching uv"), stop); !e.empty()) return e;
            if (auto e = unpack(at, file, "uv", stop); !e.empty()) return e;
        }
        if (!fs::exists(at / "src", x)) {
            if (auto e = fetch(plan.source, at / "downloads/source.tar.gz", said("Fetching F0Craft"), stop); !e.empty()) return e;
            if (auto e = unpack(at, at / "downloads/source.tar.gz", "src", stop); !e.empty()) return e;
        }
        if (progress) progress(-1, "Installing the packages, about " + size_text(plan.packages));
        if (auto e = run(at, std::string(kUv) + "exec ../uv/uv sync --frozen --no-dev", stop); !e.empty()) return e;
    } else {
        if (!ready(Part::small, at)) return "The analysis part comes first.";
        if (progress) progress(-1, "Installing the models, about " + size_text(plan.models));
        if (auto e = run(at, std::string(kUv) + "../uv/uv venv --allow-existing -p 3.11 .venv-ml && VIRTUAL_ENV=\"$PWD/.venv-ml\" exec ../uv/uv pip sync core/analysis/ml-env.txt", stop); !e.empty()) return e;
    }
    std::ofstream(mark(p, at)) << "ready\n";
    return fs::exists(mark(p, at), x) ? "" : "Could not write " + mark(p, at).string() + ".";
}

namespace {
struct Fetching : juce::ThreadWithProgressWindow {
    Part part;
    Plan plan;
    std::function<void(bool)> then;
    std::string error;
    Fetching(Part p, Plan pl, std::function<void(bool)> t)
        : juce::ThreadWithProgressWindow(p == Part::small ? "Fetching the analysis" : "Fetching the models", true, true, 15'000, "Cancel"), part(p), plan(std::move(pl)), then(std::move(t)) {}
    void run() override {
        error = install(part, plan, dir(), [this](double v, const std::string& s) { setProgress(v), setStatusMessage(s); }, [this] { return threadShouldExit(); });
    }
    void threadComplete(bool cancelled) override {
        if (!cancelled && !error.empty())
            juce::AlertWindow::showAsync(juce::MessageBoxOptions().withIconType(juce::MessageBoxIconType::WarningIcon).withTitle("Not fetched").withMessage(error).withButton("OK", 0), nullptr);
        then(!cancelled && error.empty());
        delete this;
    }
};
}  // namespace

void offer(bool models, std::function<void(bool)> done) {
    const auto plan = pinned();
    const bool small = !ready(Part::small), big = models && !ready(Part::models);
    if (!small && !big) return done(true);
    if (!plan.known()) {
        juce::AlertWindow::showAsync(juce::MessageBoxOptions().withIconType(juce::MessageBoxIconType::InfoIcon).withTitle("Analysis not on this computer")
                                         .withMessage("Importing needs the analysis part. This build can't fetch it: ./f0craft setup installs it.").withButton("OK", 0), nullptr);
        return done(false);
    }
    const auto part = small ? Part::small : Part::models;
    const auto message = small ? "Importing needs the analysis part, which isn't on this computer. Fetch it now? It is about " + size_text(size(part, plan)) + "."
                               : "Recordings and lessons need the models as well. Fetch them now? They are about " + size_text(size(part, plan)) + ".";
    juce::AlertWindow::showAsync(juce::MessageBoxOptions().withIconType(juce::MessageBoxIconType::QuestionIcon).withTitle(small ? "Fetch the analysis" : "Fetch the models")
                                     .withMessage(message).withButton("Fetch", 1).withButton("Not now", 0),
                                 [models, done, part, plan](int r) {
                                     if (r != 1) return done(false);
                                     (new Fetching(part, plan, [models, done](bool ok) { ok ? offer(models, done) : done(false); }))->launchThread();
                                 });
}

}  // namespace f0craft::desk::helper
