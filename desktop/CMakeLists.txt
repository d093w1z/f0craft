# The desktop application (docs/DESKTOP_PLAN.md). A project of its own, as JUCE and Tracktion Engine
# are big: the rest of the repository builds without them.
#
#   cmake -S desktop -B build-desktop -G Ninja && ninja -C build-desktop
cmake_minimum_required(VERSION 3.24)
project(f0craft_desktop VERSION 0.2.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)  # debug information takes 2 to 3 GB of memory a file
endif()
option(F0CRAFT_RTSAN "Check the audio callback with Clang's RealtimeSanitizer" OFF)
if(F0CRAFT_RTSAN)
  add_compile_options(-fsanitize=realtime)
  add_link_options(-fsanitize=realtime)
endif()

include(FetchContent)
# Tracktion Engine (GPLv3) and the JUCE (AGPLv3) it was tested with. Its submodule is named by an ssh
# address, so JUCE is fetched by itself.
FetchContent_Declare(juce GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG f01dd340875e9858201327f703ea0ecea26a1623)
FetchContent_Declare(tracktion GIT_REPOSITORY https://github.com/Tracktion/tracktion_engine.git GIT_TAG b17c8d41ada31c191cf23cc1387f446bb3d2f5ad
  GIT_SUBMODULES "" SOURCE_SUBDIR modules
  # RubberBand's finer engine, as f0craft-rt uses; Tracktion has no setting for it.
  # And a field's default that Clang can't compile inside std::atomic; it is zero all the same.
  PATCH_COMMAND sed -i -e s/OptionWindowShort/OptionEngineFiner/ -e "s/uint32_t lastUpdateMs = 0/uint32_t lastUpdateMs/"
    modules/tracktion_engine/timestretch/tracktion_TimeStretch.cpp modules/tracktion_engine/model/clips/tracktion_AudioClipBase.h)
FetchContent_Declare(nlohmann_json URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz FIND_PACKAGE_ARGS 3.11)
FetchContent_MakeAvailable(juce tracktion nlohmann_json)

find_package(PkgConfig REQUIRED)
pkg_check_modules(RUBBERBAND REQUIRED IMPORTED_TARGET rubberband)
pkg_check_modules(SQLITE REQUIRED IMPORTED_TARGET sqlite3)
pkg_check_modules(AUBIO REQUIRED IMPORTED_TARGET aubio)
# Tracktion looks for <rubberband/rubberband/...>, as in RubberBand's own source tree.
pkg_get_variable(RUBBERBAND_INCLUDE rubberband includedir)
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/include/rubberband)
file(CREATE_LINK ${RUBBERBAND_INCLUDE}/rubberband ${CMAKE_BINARY_DIR}/include/rubberband/rubberband SYMBOLIC)

set(RT ${CMAKE_CURRENT_SOURCE_DIR}/../engine-rt/src)
# Everything but the window; JUCE's modules are compiled once, here.
add_library(f0craft_desk STATIC src/library.cpp src/project.cpp src/sheet.cpp src/commands.cpp src/note_edit.cpp src/export.cpp src/separate.cpp src/scores.cpp src/music.cpp ${RT}/dsp/pitch_tracker.cpp)
target_include_directories(f0craft_desk PUBLIC src ${RT} ${CMAKE_BINARY_DIR}/include
  $<TARGET_PROPERTY:tracktion::tracktion_engine,INTERFACE_INCLUDE_DIRECTORIES>)
target_compile_definitions(f0craft_desk PUBLIC
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_JACK=1 JUCE_PLUGINHOST_VST3=0 JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_STRICT_REFCOUNTEDPOINTER=1
  JUCE_REPORT_APP_USAGE=0 JUCE_DISPLAY_SPLASH_SCREEN=0
  TRACKTION_ENABLE_TIMESTRETCH_RUBBERBAND=1
  INTERFACE $<TARGET_PROPERTY:f0craft_desk,COMPILE_DEFINITIONS>)
target_link_libraries(f0craft_desk
  PRIVATE tracktion::tracktion_engine juce::juce_audio_utils juce::juce_recommended_config_flags
  PUBLIC atomic PkgConfig::RUBBERBAND PkgConfig::SQLITE PkgConfig::AUBIO nlohmann_json::nlohmann_json)

# The name other JACK programs and PipeWire show.
set_source_files_properties(${juce_SOURCE_DIR}/modules/juce_audio_devices/juce_audio_devices.cpp PROPERTIES COMPILE_DEFINITIONS "JUCE_JACK_CLIENT_NAME=\"F0Craft\"")

# f0craft-rt's engine, in the application, on Tracktion's sound card (src/ears.cpp).
add_subdirectory(../engine-rt ${CMAKE_BINARY_DIR}/engine-rt EXCLUDE_FROM_ALL)
juce_add_binary_data(f0craft_files SOURCES fonts/AtkinsonHyperlegible-Regular.ttf fonts/AtkinsonHyperlegible-Bold.ttf ../ui/public/demo.mid)
add_executable(f0craft-desktop src/app.cpp src/live_view.cpp src/studio_view.cpp src/arrangement.cpp src/model.cpp src/kit.cpp src/theme.cpp src/music.cpp
  src/engine.cpp src/ears.cpp src/sound_card.cpp src/api.cpp src/timeline.cpp src/tracks_view.cpp src/mixer_view.cpp)
target_link_libraries(f0craft-desktop PRIVATE f0craft_desk f0craft_session f0craft_files)
target_compile_definitions(f0craft-desktop PRIVATE F0CRAFT_VERSION="${PROJECT_VERSION}" F0CRAFT_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/.."
  JUCE_APPLICATION_NAME_STRING="F0Craft" JUCE_APPLICATION_VERSION_STRING="${PROJECT_VERSION}")

enable_testing()
add_executable(proof tests/proof.cpp)
target_link_libraries(proof PRIVATE f0craft_desk)
target_link_options(proof PRIVATE -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free)  # to count them in the audio callback
add_test(NAME proof COMMAND proof)
add_executable(speed_test tests/speed_test.cpp)
target_link_libraries(speed_test PRIVATE f0craft_desk)
add_test(NAME speed_test COMMAND speed_test)
add_executable(project_test tests/project_test.cpp)
target_link_libraries(project_test PRIVATE f0craft_desk)
target_compile_options(project_test PRIVATE -UNDEBUG)
add_test(NAME project_test COMMAND project_test)
add_executable(arrange_test tests/arrange_test.cpp)
target_link_libraries(arrange_test PRIVATE f0craft_desk)
target_compile_options(arrange_test PRIVATE -UNDEBUG)
add_test(NAME arrange_test COMMAND arrange_test)
add_executable(tracks_test tests/tracks_test.cpp)
target_link_libraries(tracks_test PRIVATE f0craft_desk)
target_compile_options(tracks_test PRIVATE -UNDEBUG)
add_test(NAME tracks_test COMMAND tracks_test)
add_executable(undo_test tests/undo_test.cpp)
target_link_libraries(undo_test PRIVATE f0craft_desk)
target_compile_options(undo_test PRIVATE -UNDEBUG)
add_test(NAME undo_test COMMAND undo_test)
add_executable(drop_test tests/drop_test.cpp)
target_link_libraries(drop_test PRIVATE f0craft_desk)
target_compile_options(drop_test PRIVATE -UNDEBUG)
add_test(NAME drop_test COMMAND drop_test)
add_executable(files_test tests/files_test.cpp)
target_link_libraries(files_test PRIVATE f0craft_desk)
target_compile_options(files_test PRIVATE -UNDEBUG)
add_test(NAME files_test COMMAND files_test)
add_executable(keys_test tests/keys_test.cpp)
target_link_libraries(keys_test PRIVATE f0craft_desk)
target_compile_options(keys_test PRIVATE -UNDEBUG)
add_test(NAME keys_test COMMAND keys_test)
add_executable(ears_test tests/ears_test.cpp src/ears.cpp src/sound_card.cpp)
target_link_libraries(ears_test PRIVATE f0craft_desk f0craft_session)
target_compile_options(ears_test PRIVATE -UNDEBUG)
add_test(NAME ears_test COMMAND ears_test)
add_executable(model_test tests/model_test.cpp src/model.cpp src/engine.cpp src/ears.cpp src/sound_card.cpp src/api.cpp src/music.cpp)
target_link_libraries(model_test PRIVATE f0craft_desk f0craft_session f0craft_files)
target_compile_definitions(model_test PRIVATE F0CRAFT_ROOT="")
target_compile_options(model_test PRIVATE -UNDEBUG)
add_test(NAME model_test COMMAND model_test)
add_executable(music_test tests/music_test.cpp src/music.cpp)
target_include_directories(music_test PRIVATE src)
target_link_libraries(music_test PRIVATE f0craft_schema)
target_compile_options(music_test PRIVATE -UNDEBUG)
add_test(NAME music_test COMMAND music_test)
add_executable(commands_test tests/commands_test.cpp)
target_link_libraries(commands_test PRIVATE f0craft_desk)
target_compile_options(commands_test PRIVATE -UNDEBUG)
add_test(NAME commands_test COMMAND commands_test)
add_executable(clips_test tests/clips_test.cpp)
target_link_libraries(clips_test PRIVATE f0craft_desk)
target_compile_options(clips_test PRIVATE -UNDEBUG)
add_test(NAME clips_test COMMAND clips_test)
add_executable(separate_test tests/separate_test.cpp)
target_link_libraries(separate_test PRIVATE f0craft_desk)
target_compile_options(separate_test PRIVATE -UNDEBUG)
add_test(NAME separate_test COMMAND separate_test)
add_executable(roll_test tests/roll_test.cpp)
target_link_libraries(roll_test PRIVATE f0craft_desk)
target_compile_options(roll_test PRIVATE -UNDEBUG)
add_test(NAME roll_test COMMAND roll_test)
add_executable(quantize_test tests/quantize_test.cpp)
target_link_libraries(quantize_test PRIVATE f0craft_desk)
target_compile_options(quantize_test PRIVATE -UNDEBUG)
add_test(NAME quantize_test COMMAND quantize_test)
add_executable(velocity_test tests/velocity_test.cpp)
target_link_libraries(velocity_test PRIVATE f0craft_desk)
target_compile_options(velocity_test PRIVATE -UNDEBUG)
add_test(NAME velocity_test COMMAND velocity_test)
add_executable(thirty_test tests/thirty_test.cpp)
target_link_libraries(thirty_test PRIVATE f0craft_desk)
target_compile_options(thirty_test PRIVATE -UNDEBUG)
add_test(NAME thirty_test COMMAND thirty_test)
add_executable(scores_test tests/scores_test.cpp)
target_link_libraries(scores_test PRIVATE f0craft_desk)
target_compile_definitions(scores_test PRIVATE F0CRAFT_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/..")
target_compile_options(scores_test PRIVATE -UNDEBUG)
add_test(NAME scores_test COMMAND scores_test)
add_executable(render_test tests/render_test.cpp)
target_link_libraries(render_test PRIVATE f0craft_desk)
target_compile_options(render_test PRIVATE -UNDEBUG)
add_test(NAME render_test COMMAND render_test)
add_executable(mixer_test tests/mixer_test.cpp)
target_link_libraries(mixer_test PRIVATE f0craft_desk)
target_compile_options(mixer_test PRIVATE -UNDEBUG)
add_test(NAME mixer_test COMMAND mixer_test)
add_executable(instruments_test tests/instruments_test.cpp)
target_link_libraries(instruments_test PRIVATE f0craft_desk)
target_compile_options(instruments_test PRIVATE -UNDEBUG)
add_test(NAME instruments_test COMMAND instruments_test)
