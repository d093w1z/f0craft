add_library(f0craft_schema INTERFACE)
target_include_directories(f0craft_schema INTERFACE src)
target_link_libraries(f0craft_schema INTERFACE nlohmann_json::nlohmann_json)

add_executable(umds_roundtrip tests/umds_roundtrip.cpp)
target_link_libraries(umds_roundtrip PRIVATE f0craft_schema)

find_package(PkgConfig REQUIRED)
pkg_check_modules(ALSA REQUIRED IMPORTED_TARGET alsa)
find_package(Threads REQUIRED)

add_library(f0craft_midi src/midi/alsa_midi_capture.cpp src/midi/take_builder.cpp)
target_link_libraries(f0craft_midi PUBLIC f0craft_schema PkgConfig::ALSA Threads::Threads)
target_compile_options(f0craft_midi PRIVATE -Wall -Wextra -Wno-missing-field-initializers)

add_executable(f0craft-midi-capture src/apps/f0craft_midi_capture.cpp)
target_link_libraries(f0craft-midi-capture PRIVATE f0craft_midi)

foreach(t spsc_test take_builder_test)
  add_executable(${t} tests/${t}.cpp)
  target_link_libraries(${t} PRIVATE f0craft_midi)
  target_compile_options(${t} PRIVATE -UNDEBUG)
  add_test(NAME ${t} COMMAND ${t})
endforeach()
