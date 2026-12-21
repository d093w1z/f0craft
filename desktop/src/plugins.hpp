// Plugins of other makers, VST3 and LV2. A scan opens each in a process of its own (the program again, started
// by Tracktion with a line that te::PluginManager::startChildProcessPluginScan knows): one that crashes, or takes
// more than 30 s, takes only that process with it and goes on the block list, which later scans pass over.
#pragma once

#include <tracktion_engine/tracktion_engine.h>

namespace f0craft::desk::plugins {

namespace te = tracktion;

void use(te::Engine& e);  // our scanner on the engine's list; once, after the engine is made
// The folders of every format, or `where` for them all. Blocking, on any thread.
void scan(te::Engine& e, const juce::FileSearchPath& where = {});
void stop(te::Engine& e);  // a scan on another thread ends after the plugin it is at
juce::Array<juce::PluginDescription> found(te::Engine& e);  // by name
juce::StringArray blocked(te::Engine& e);
void unblock(te::Engine& e);

}  // namespace f0craft::desk::plugins
