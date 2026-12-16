cmake_minimum_required(VERSION 3.24)
project(f0craft LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

include(FetchContent)
FetchContent_Declare(nlohmann_json
  URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
  FIND_PACKAGE_ARGS 3.11)
FetchContent_MakeAvailable(nlohmann_json)

enable_testing()
add_subdirectory(engine-rt)
add_subdirectory(experiments/02-harmonica-pitch)
add_subdirectory(experiments/08-chords)
add_subdirectory(experiments/11-instrument-validation)
if(NOT ANDROID)
  add_subdirectory(experiments/01-midi-capture)
  add_subdirectory(experiments/05-jam-sync)
  add_subdirectory(experiments/13-reliability)
endif()
