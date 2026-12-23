// Plugins: a scan that meets one that crashes when loaded survives it, and the plugin is on the block list.
#include "plugins.hpp"
#include "project.hpp"

#include <cassert>

using namespace f0craft::desk;

int main(int argc, char** argv) {
    const juce::ScopedJuceInitialiser_GUI juce_;
    // The scan starts this program again, to open the plugin in.
    if (te::PluginManager::startChildProcessPluginScan(juce::StringArray(argv + 1, argc - 1).joinIntoString(" "))) {
        juce::MessageManager::getInstance()->runDispatchLoop();
        return 0;
    }
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-plugins-test"), nullptr, std::make_unique<Behaviour>());
    plugins::use(engine);
    plugins::unblock(engine);
    const juce::File folder(F0CRAFT_TEST_PLUGINS);
    const auto crash = folder.getChildFile("crash.vst3");
    #ifdef _WIN32
    assert(crash.getChildFile("Contents/x86_64-win/crash.vst3").existsAsFile());
#else
    assert(crash.getChildFile("Contents/x86_64-linux/crash.so").existsAsFile());
#endif

    const auto began = juce::Time::getMillisecondCounterHiRes();
    plugins::scan(engine, juce::FileSearchPath(folder.getFullPathName()));
    assert(juce::Time::getMillisecondCounterHiRes() - began < 30'000);
    const auto blocked = plugins::blocked(engine);
    assert(blocked.size() == 1 && juce::File(blocked[0]) == crash);
    assert(plugins::found(engine).isEmpty());

    plugins::scan(engine, juce::FileSearchPath(folder.getFullPathName()));  // passed over now
    assert(plugins::blocked(engine).size() == 1);
    plugins::unblock(engine);
    assert(plugins::blocked(engine).isEmpty());
    return 0;
}
