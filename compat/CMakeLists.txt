cmake_minimum_required(VERSION 3.20)
project(tod_compat LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT ANDROID)
    # The original image and every pointer in it are 32-bit. The Windows code
    # only guarantees 4-byte stack alignment, so realign at entry to functions
    # that call into SSE-using Linux libraries (SDL2, FFmpeg).
    add_compile_options(-m32 -msse2 -mfpmath=sse -O3 -Wall -Wextra -Wpedantic)
    add_link_options(-m32)
endif()

add_library(pe_loader STATIC
    src/pe_image.cpp
)
target_include_directories(pe_loader PUBLIC include)

find_package(Threads REQUIRED)

# Functions that can be entered directly from the 2005 Windows game code use
# force_align_arg_pointer, but the game only guarantees 4-byte stack alignment
# at call sites.  Clang otherwise copies incoming arguments with aligned SSE
# moves from ebp+8 (movaps), which faults when the Windows caller's stack is
# not 16-byte aligned.  Disable SSE codegen for those translation units so
# arguments are read with unaligned scalar/x87 loads while the prologue still
# realigns esp for outgoing calls into SDL/FFmpeg/Vulkan.
set(TOD_COMPAT_GAME_ENTRY_SOURCES
    src/win32_shims.cpp
    src/d3d9_shims.cpp
    src/dsound_shims.cpp
    src/dinput_shims.cpp
    src/bink_shims.cpp
    src/executor.cpp
    src/game_trace.cpp
    src/mission_compat.cpp
    src/resolution_compat.cpp
)
if(NOT ANDROID OR CMAKE_SIZEOF_VOID_P EQUAL 4)
    set_source_files_properties(${TOD_COMPAT_GAME_ENTRY_SOURCES}
        PROPERTIES COMPILE_OPTIONS "-mno-sse")
endif()

set(TOD_COMPAT_SOURCES
    src/main.cpp
    src/executor.cpp
    src/win32_shims.cpp
    src/virtual_memory.cpp
    src/dinput_shims.cpp
    src/sdl_input.cpp
    src/android_touch.cpp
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
)

if(ANDROID)
    if(NOT SDL2_ROOT)
        message(FATAL_ERROR "SDL2_ROOT must point to the Android SDL2 prefix")
    endif()
    if(NOT FFMPEG_ROOT)
        message(FATAL_ERROR "FFMPEG_ROOT must point to the Android FFmpeg prefix")
    endif()

    add_library(tod_compat SHARED
        ${TOD_COMPAT_SOURCES}
        src/android_port.cpp
    )
    target_include_directories(tod_compat PRIVATE
        include
        ${SDL2_ROOT}/include/SDL2
        ${FFMPEG_ROOT}/include
    )
    target_compile_options(tod_compat PRIVATE -O2 -Wall -Wextra -Wpedantic)
    target_link_libraries(tod_compat PRIVATE
        pe_loader
        Threads::Threads
        ${SDL2_ROOT}/lib/libSDL2.so
        ${FFMPEG_ROOT}/lib/libavformat.a
        ${FFMPEG_ROOT}/lib/libavcodec.a
        ${FFMPEG_ROOT}/lib/libswscale.a
        ${FFMPEG_ROOT}/lib/libavutil.a
        log
        android
        dl
        m
        z
    )
    target_link_options(tod_compat PRIVATE -Wl,--no-undefined)
    set_target_properties(tod_compat PROPERTIES
        OUTPUT_NAME main
        PREFIX lib
    )
    return()
endif()

add_executable(tod_compat ${TOD_COMPAT_SOURCES})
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

add_executable(android_paths_tests
    tests/android_paths_tests.cpp
)
target_include_directories(android_paths_tests PRIVATE include)

add_executable(virtual_memory_tests
    tests/virtual_memory_tests.cpp
    src/virtual_memory.cpp
)
target_include_directories(virtual_memory_tests PRIVATE include)
target_link_libraries(virtual_memory_tests PRIVATE Threads::Threads)

add_executable(bink_timing_tests tests/bink_timing_tests.cpp)
target_include_directories(bink_timing_tests PRIVATE include)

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
    src/android_touch.cpp
)
target_include_directories(input_tests PRIVATE include ${SDL2_INCLUDE_DIRS})
target_link_libraries(input_tests PRIVATE ${SDL2_LIBRARIES} Threads::Threads)

add_executable(android_touch_tests
    tests/android_touch_tests.cpp
    src/android_touch.cpp
)
target_include_directories(android_touch_tests PRIVATE include)

enable_testing()
add_test(NAME pe_loader_tests COMMAND pe_loader_tests)
add_test(NAME fps_overlay_tests COMMAND fps_overlay_tests)
add_test(NAME render_backend_tests COMMAND render_backend_tests)
add_test(NAME resolution_tests COMMAND resolution_tests)
add_test(NAME texture_combiner_tests COMMAND texture_combiner_tests)
add_test(NAME win32_path_tests COMMAND win32_path_tests)
add_test(NAME android_paths_tests COMMAND android_paths_tests)
add_test(NAME virtual_memory_tests COMMAND virtual_memory_tests)
add_test(NAME bink_timing_tests COMMAND bink_timing_tests)
add_test(NAME mission_tests COMMAND mission_tests)
add_test(NAME audio_mixer_tests COMMAND audio_mixer_tests)
add_test(NAME input_tests COMMAND input_tests)
add_test(NAME android_touch_tests COMMAND android_touch_tests)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME debug_launcher_tests COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/debug_launcher.py --selftest)
endif()
