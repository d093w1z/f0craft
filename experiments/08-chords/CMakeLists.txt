if(TARGET f0craft_pitch)
  add_executable(chord_analyze chord_analyze.cpp)
  target_link_libraries(chord_analyze PRIVATE f0craft_pitch nlohmann_json::nlohmann_json)
endif()
