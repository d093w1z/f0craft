// What Linux and Windows do differently: the folders, the time of day, and starting the Python part.
#pragma once

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

namespace f0craft::desk::os {

std::filesystem::path data();    // F0CRAFT_DATA, else ~/.local/share/f0craft (Windows: %LOCALAPPDATA%\F0Craft)
std::filesystem::path config();  // F0CRAFT_CONFIG, else ~/.config/f0craft (Windows: %APPDATA%\F0Craft)
std::filesystem::path python(const std::filesystem::path& venv);  // a virtual environment's interpreter

// A program started in a folder; it ends with this one, also when this one crashes. <= 0 when it did not start.
std::intptr_t start(const std::filesystem::path& program, const std::vector<std::string>& args, const std::filesystem::path& dir);
void stop(std::intptr_t child);  // asks it to end, and waits for it up to 2 s

std::tm utc(std::time_t t);

}  // namespace f0craft::desk::os
