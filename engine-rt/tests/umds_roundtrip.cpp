// Reads a UMDS document, parses it into C++ structs and writes it back to stdout.
// Used by core/schema/test_umds.py for C++ <-> Python round-trip checks.
#include "schema/umds.hpp"

#include <fstream>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) { std::cerr << "usage: umds_roundtrip <file.f0c>\n"; return 2; }
    try {
        std::ifstream in(argv[1]);
        auto doc = nlohmann::json::parse(in).get<f0craft::umds::Document>();
        std::cout << nlohmann::json(doc).dump(2) << '\n';
    } catch (const std::exception& e) {
        std::cerr << "umds_roundtrip: " << e.what() << '\n';
        return 1;
    }
}
