cmake_minimum_required(VERSION 3.20)
project(tod_compat LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The original image and every pointer in it are 32-bit. The Windows code only
# guarantees 4-byte stack alignment, so realign at entry to functions that call
# into SSE-using Linux libraries (SDL2, FFmpeg).
add_compile_options(-m32 -msse2 -mfpmath=sse -O3 -Wall -Wextra -Wpedantic)
add_link_options(-m32)

add_library(pe_loader STATIC
    src/pe_image.cpp
)
target_include_directories(pe_loader PUBLIC include)

find_package(Threads REQUIRED)

add_executable(tod_compat
    src/main.cpp
    src/executor.cpp
    src/win32_shims.cpp
    src/dinput_shims.cpp
    src/sdl_input.cpp
    src/dsound_shims.cpp
    src/audio_mixer.cpp
    src/d3d9_shims.cpp
    src/render_backend.cpp
    src/fps_overlay.cpp
    src/bink_shims.cpp
    src/inline_hook.cpp
    src/game_trace.cpp
    src/resolution_compat.cpp
    src/mission_compat.cpp
    src/mod_loader.cpp
    src/ghost_rider.cpp
    src/game_state.cpp
    src/game_state_hooks.cpp
)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)

target_include_directories(tod_compat PRIVATE ${SDL2_INCLUDE_DIRS})
target_link_libraries(tod_compat PRIVATE
    pe_loader
    Threads::Threads
    ${SDL2_LIBRARIES}
    avformat
    avcodec
    swscale
    avutil
)

add_executable(pe_loader_tests
    tests/pe_image_tests.cpp
)
target_link_libraries(pe_loader_tests PRIVATE pe_loader)

add_executable(fps_overlay_tests
    tests/fps_overlay_tests.cpp
    src/fps_overlay.cpp
)
target_include_directories(fps_overlay_tests PRIVATE include)

add_executable(render_backend_tests
    tests/render_backend_tests.cpp
    src/render_backend.cpp
)
target_include_directories(render_backend_tests PRIVATE include ${SDL2_INCLUDE_DIRS})
target_link_libraries(render_backend_tests PRIVATE ${SDL2_LIBRARIES} ${CMAKE_DL_LIBS})

add_executable(resolution_tests
    tests/resolution_tests.cpp
)
target_include_directories(resolution_tests PRIVATE include)

add_executable(texture_combiner_tests
    tests/texture_combiner_tests.cpp
)
target_include_directories(texture_combiner_tests PRIVATE include)

add_executable(win32_path_tests
    tests/win32_path_tests.cpp
)
target_include_directories(win32_path_tests PRIVATE include)

add_executable(mission_tests
    tests/mission_tests.cpp
)
target_include_directories(mission_tests PRIVATE include)

add_executable(audio_mixer_tests
    tests/audio_mixer_tests.cpp
    src/audio_mixer.cpp
)
target_include_directories(audio_mixer_tests PRIVATE include ${SDL2_INCLUDE_DIRS})
target_link_libraries(audio_mixer_tests PRIVATE ${SDL2_LIBRARIES} Threads::Threads)

add_executable(input_tests
    tests/input_tests.cpp
    src/sdl_input.cpp
)
target_include_directories(input_tests PRIVATE include ${SDL2_INCLUDE_DIRS})
target_link_libraries(input_tests PRIVATE ${SDL2_LIBRARIES} Threads::Threads)

add_executable(mod_loader_tests
    tests/mod_loader_tests.cpp
    src/mod_loader.cpp
)
target_include_directories(mod_loader_tests PRIVATE include)
target_link_libraries(mod_loader_tests PRIVATE Threads::Threads)

add_executable(ghost_rider_tests
    tests/ghost_rider_tests.cpp
    src/ghost_rider.cpp
    src/mod_loader.cpp
    src/sdl_input.cpp
)
target_include_directories(ghost_rider_tests PRIVATE include ${SDL2_INCLUDE_DIRS})
target_link_libraries(ghost_rider_tests PRIVATE
    Threads::Threads
    ${SDL2_LIBRARIES}
    avformat
    avcodec
    swscale
    avutil
)

add_executable(game_state_tests tests/game_state_tests.cpp src/game_state.cpp)
target_include_directories(game_state_tests PRIVATE include)

enable_testing()
add_test(NAME game_state_tests COMMAND game_state_tests)
add_test(NAME pe_loader_tests COMMAND pe_loader_tests)
add_test(NAME fps_overlay_tests COMMAND fps_overlay_tests)
add_test(NAME render_backend_tests COMMAND render_backend_tests)
add_test(NAME resolution_tests COMMAND resolution_tests)
add_test(NAME texture_combiner_tests COMMAND texture_combiner_tests)
add_test(NAME win32_path_tests COMMAND win32_path_tests)
add_test(NAME mission_tests COMMAND mission_tests)
add_test(NAME audio_mixer_tests COMMAND audio_mixer_tests)
add_test(NAME input_tests COMMAND input_tests)
add_test(NAME mod_loader_tests COMMAND mod_loader_tests)
add_test(NAME ghost_rider_tests COMMAND ghost_rider_tests)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME debug_launcher_tests COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/debug_launcher.py --selftest)
    add_test(NAME naz_pack_tests COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../tools/test_naz_pack.py)
endif()
