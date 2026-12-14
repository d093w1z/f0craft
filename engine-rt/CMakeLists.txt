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

# --- Harmonica DSP (Phase 2) ---
add_library(f0craft_dsp src/dsp/richter.cpp src/dsp/bend_classifier.cpp)
target_include_directories(f0craft_dsp PUBLIC src)
target_compile_options(f0craft_dsp PRIVATE -Wall -Wextra -Wno-missing-field-initializers)

foreach(t richter_test bend_classifier_test)
  add_executable(${t} tests/${t}.cpp)
  target_link_libraries(${t} PRIVATE f0craft_dsp)
  target_compile_options(${t} PRIVATE -UNDEBUG)
  add_test(NAME ${t} COMMAND ${t})
endforeach()

pkg_check_modules(AUBIO IMPORTED_TARGET aubio)
if(AUBIO_FOUND)
  add_library(f0craft_pitch src/dsp/pitch_tracker.cpp)
  target_link_libraries(f0craft_pitch PUBLIC f0craft_dsp PkgConfig::AUBIO)
  target_compile_options(f0craft_pitch PRIVATE -Wall -Wextra)
else()
  message(WARNING "aubio not found: harmonica pitch tracker not built (Arch: pacman -S aubio)")
endif()
