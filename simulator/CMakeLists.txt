cmake_minimum_required(VERSION 3.16)
project(soundboard_simulator LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/dist")
file(MAKE_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")

set(LV_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/lv_conf.h" CACHE STRING "" FORCE)
set(LV_CONF_INCLUDE_SIMPLE ON CACHE BOOL "" FORCE)

include(FetchContent)
FetchContent_Declare(
  lvgl
  GIT_REPOSITORY https://github.com/lvgl/lvgl.git
  GIT_TAG v8.4.0
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(lvgl)

add_executable(soundboard_sim
  wasm_main.cpp
  audio_stub.cpp
  ../src/GUI.cpp
)
target_include_directories(soundboard_sim PRIVATE ../src .)
target_compile_definitions(soundboard_sim PRIVATE LV_CONF_INCLUDE_SIMPLE)
target_link_libraries(soundboard_sim PRIVATE lvgl m)

set_target_properties(soundboard_sim PROPERTIES SUFFIX ".js")
target_link_options(soundboard_sim PRIVATE
  "-sWASM=1"
  "-sALLOW_MEMORY_GROWTH=1"
  "-sEXPORTED_FUNCTIONS=['_main','_simulator_set_audio_files']"
  "-sEXPORTED_RUNTIME_METHODS=['ccall']"
  "-sNO_EXIT_RUNTIME=1"
)

configure_file(index.html "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/index.html" COPYONLY)
