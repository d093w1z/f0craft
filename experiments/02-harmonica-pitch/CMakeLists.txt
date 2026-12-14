if(TARGET f0craft_pitch)
  add_executable(harmonica_analyze harmonica_analyze.cpp)
  target_link_libraries(harmonica_analyze PRIVATE f0craft_pitch nlohmann_json::nlohmann_json)
endif()
