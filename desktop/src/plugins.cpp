#include "plugins.hpp"

#include <tracktion_engine/plugins/tracktion_PluginScanHelpers.h>

#include <atomic>

namespace f0craft::desk::plugins {

namespace {
std::atomic<bool> stopping{false};

// Tracktion's own scanner, but every format in the other process, and no second try after a crash.
struct Scanner : te::PluginScanHelpers::CustomScanner {
    using CustomScanner::CustomScanner;
    bool findPluginTypesFor(juce::AudioPluginFormat& format, juce::OwnedArray<juce::PluginDescription>& result, const juce::String& file) override {
        if (engine.getPluginManager().knownPluginList.getBlacklistedFiles().contains(file)) return false;  // stays blocked
        if (shouldAbortScan()) return true;
        if (!masterProcess) masterProcess = std::make_unique<te::PluginScanHelpers::PluginScanMasterProcess>(engine);
        if (!masterProcess->ensureChildProcessLaunched()) return masterProcess.reset(), true;
        const int id = juce::Random().nextInt();
        if (masterProcess->sendScanRequest(format, file, id) && masterProcess->waitForReply(id, file, result, *this)) {
            keepUpdateTimesOfUnchangedPlugins(result);
            return true;
        }
        masterProcess.reset();     // crashed or hung: the next in a new process
        return shouldAbortScan();  // stopped: not its fault
    }
};
}  // namespace

void use(te::Engine& e) {
    auto& pm = e.getPluginManager();
    auto s = std::make_unique<Scanner>(e);
    pm.abortCurrentPluginScan = [c = s.get()] { c->cancelScan(); };
    pm.knownPluginList.setCustomScanner(std::move(s));
}

void scan(te::Engine& e, const juce::FileSearchPath& where) {
    stopping = false;
    auto& pm = e.getPluginManager();
    for (auto* f : pm.pluginFormatManager.getFormats()) {
        if (!f->canScanForPlugins()) continue;
        juce::PluginDirectoryScanner s(pm.knownPluginList, *f, where.getNumPaths() > 0 ? where : f->getDefaultLocationsToSearch(), true, {}, true);
        juce::String name;
        while (!stopping && s.scanNextFile(true, name)) {}
    }
}

void stop(te::Engine& e) {
    stopping = true;
    if (auto& f = e.getPluginManager().abortCurrentPluginScan) f();
}

juce::Array<juce::PluginDescription> found(te::Engine& e) {
    auto v = e.getPluginManager().knownPluginList.getTypes();
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.name.compareIgnoreCase(b.name) < 0; });
    return v;
}

juce::StringArray blocked(te::Engine& e) { return e.getPluginManager().knownPluginList.getBlacklistedFiles(); }
void unblock(te::Engine& e) { e.getPluginManager().knownPluginList.clearBlacklistedFiles(); }

}  // namespace f0craft::desk::plugins
