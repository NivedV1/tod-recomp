cmake_minimum_required(VERSION 3.20)
project(tod_native LANGUAGES CXX)

option(PLATFORM_LINUX "Build the native Linux port instead of the Windows DLL/EXE" ON)
option(BUILD_CORE_ONLY "Compile only the platform-neutral core subset" ON)

if(NOT PLATFORM_LINUX)
    message(FATAL_ERROR "Windows builds still use the Visual Studio .vcxproj files in this tree")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_definitions(PLATFORM_LINUX INCLUDE_FIXES OPENGL)
# The engine uses 32-bit layouts and passes DirectXMath vectors across targets.
add_compile_options(-m32 -msse2 -fpermissive -Wall -Wextra -Wno-unused-parameter -Wno-unused-variable -Wno-changes-meaning)
add_link_options(-m32)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/linux_core_sources.cmake)

add_library(tod_core OBJECT ${TOD_CORE_SOURCES})
target_include_directories(tod_core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/TOD1
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/directxmath/include
)

# Keep the initializer and its platform-facing scene dependencies outside the
# measured platform-neutral subset.
add_library(tod_engine_init OBJECT TOD1/KapowEngineClass.cpp)
target_include_directories(tod_engine_init PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/TOD1
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/directxmath/include
)

# Scene-graph objects needed by the initializer.
add_library(tod_engine_scene OBJECT
    TOD1/Node.cpp
    TOD1/Camera.cpp
    TOD1/RenderList.cpp
    TOD1/CollisionList.cpp
    TOD1/CollisionProbe.cpp
    TOD1/ModelAsset.cpp
    TOD1/Light.cpp
    TOD1/ParticleSystem.cpp
    TOD1/MeshBuffer.cpp
    TOD1/Navigator.cpp
    TOD1/QuaternionType.cpp
    TOD1/Sprite.cpp
    TOD1/TextBox.cpp
    TOD1/VertexBuffer.cpp
    TOD1/IndexBuffer.cpp
    TOD1/Texture.cpp
    TOD1/SurroundGeometry.cpp
    TOD1/StreamedSoundBuffer.cpp
    TOD1/MeshBuffer_Dx9.cpp
    TOD1/DieselPowerSound.cpp
    TOD1/LoadScreenInfo.cpp
    TOD1/MoviePlayer.cpp
    platform/linux/FrameBuffer_Linux.cpp
    platform/linux/StreamedSoundBuffers_Linux.cpp
)
target_include_directories(tod_engine_scene PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/TOD1
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/directxmath/include
)

# Step 3: SDL2 platform layer + POSIX file helpers.
find_package(PkgConfig REQUIRED)
# The whole tree is built with -m32, so query the 32-bit SDL2 installation.
find_program(SDL2_I686_PKG_CONFIG i686-linux-gnu-pkg-config)
if(SDL2_I686_PKG_CONFIG)
    set(PKG_CONFIG_EXECUTABLE ${SDL2_I686_PKG_CONFIG})
endif()
pkg_check_modules(SDL2 REQUIRED sdl2)
pkg_check_modules(GL REQUIRED gl)
pkg_check_modules(AVCODEC REQUIRED libavcodec)
pkg_check_modules(AVFORMAT REQUIRED libavformat)
pkg_check_modules(AVUTIL REQUIRED libavutil)
pkg_check_modules(SWSCALE REQUIRED libswscale)
pkg_check_modules(SWR REQUIRED libswresample)
pkg_check_modules(ZLIB REQUIRED IMPORTED_TARGET zlib)
pkg_get_variable(LINUX_LIBRARY_DIR zlib libdir)
find_library(VORBISFILE_LIBRARY NAMES vorbisfile libvorbisfile.so.3
    HINTS "${LINUX_LIBRARY_DIR}" NO_DEFAULT_PATH REQUIRED)

add_library(tod_timer STATIC TOD1/Timer_Linux.cpp)
target_include_directories(tod_timer PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/TOD1)

add_executable(timer_smoke platform/linux/timer_smoke.cpp)
target_link_libraries(timer_smoke PRIVATE tod_timer)

add_library(tod_platform OBJECT
    platform/linux/Platform_Linux.cpp
    platform/linux/Platform_Engine_Linux.cpp
    TOD1/File_Linux.cpp
    TOD1/FileBuffer_Linux.cpp
)
target_include_directories(tod_platform PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/TOD1
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/directxmath/include
    ${SDL2_INCLUDE_DIRS}
)
target_compile_options(tod_platform PRIVATE ${SDL2_CFLAGS_OTHER})
target_link_libraries(tod_platform PUBLIC tod_timer)

# Step 8: native entry point mirroring the original WinMain startup sequence.
add_executable(tod_native
    platform/linux/main_native.cpp
    platform/linux/Debug_Linux.cpp
    TOD1/GfxInternal_OGL.cpp
    gfx/Texture_OGL.cpp
    gfx/MeshBuffer_OGL.cpp
    audio/GameSound_Linux.cpp
    video/Intro_Linux.cpp
    video/MoviePlayer_Linux.cpp
    video/BinkWrapper_Linux.cpp
    audio/AudioStream_Linux.cpp
)
target_include_directories(tod_native PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/TOD1
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/directxmath/include
    ${CMAKE_CURRENT_SOURCE_DIR}/audio
    ${CMAKE_CURRENT_SOURCE_DIR}/gfx
    ${CMAKE_CURRENT_SOURCE_DIR}/video
    ${SDL2_INCLUDE_DIRS}
    ${GL_INCLUDE_DIRS}
    ${AVCODEC_INCLUDE_DIRS} ${AVFORMAT_INCLUDE_DIRS} ${AVUTIL_INCLUDE_DIRS}
    ${SWSCALE_INCLUDE_DIRS} ${SWR_INCLUDE_DIRS}
)
target_compile_options(tod_native PRIVATE ${SDL2_CFLAGS_OTHER} ${GL_CFLAGS_OTHER}
    ${AVCODEC_CFLAGS_OTHER} ${AVFORMAT_CFLAGS_OTHER} ${AVUTIL_CFLAGS_OTHER}
    ${SWSCALE_CFLAGS_OTHER} ${SWR_CFLAGS_OTHER})
target_link_directories(tod_native PRIVATE ${SDL2_LIBRARY_DIRS} ${GL_LIBRARY_DIRS}
    ${AVCODEC_LIBRARY_DIRS} ${AVFORMAT_LIBRARY_DIRS} ${AVUTIL_LIBRARY_DIRS}
    ${SWSCALE_LIBRARY_DIRS} ${SWR_LIBRARY_DIRS})
target_link_libraries(tod_native PRIVATE
    $<TARGET_OBJECTS:tod_core>
    $<TARGET_OBJECTS:tod_engine_init>
    $<TARGET_OBJECTS:tod_engine_scene>
    $<TARGET_OBJECTS:tod_engine_renderer>
    $<TARGET_OBJECTS:tod_input>
    $<TARGET_OBJECTS:tod_platform>
    $<TARGET_OBJECTS:tod_video>
    $<TARGET_OBJECTS:tod_audio>
    tod_timer
    PkgConfig::ZLIB
    ${VORBISFILE_LIBRARY}
    ${SDL2_LIBRARIES}
    ${GL_LIBRARIES}
    ${AVCODEC_LIBRARIES} ${AVFORMAT_LIBRARIES} ${AVUTIL_LIBRARIES}
    ${SWSCALE_LIBRARIES} ${SWR_LIBRARIES}
)

add_executable(tod_smoke platform/linux/main_linux.cpp platform/linux/Platform_Linux.cpp)
target_include_directories(tod_smoke PRIVATE ${SDL2_INCLUDE_DIRS})
target_compile_options(tod_smoke PRIVATE ${SDL2_CFLAGS_OTHER})
target_link_directories(tod_smoke PRIVATE ${SDL2_LIBRARY_DIRS})
target_link_libraries(tod_smoke PRIVATE ${SDL2_LIBRARIES})

# Step 4: OpenGL backend (window/context/clear/swap; full engine mapping pending).
add_library(tod_gfx_opengl OBJECT
    gfx/GfxInternal_OGL.cpp
    gfx/Texture_OGL.cpp
    gfx/MeshBuffer_OGL.cpp
)
target_include_directories(tod_gfx_opengl PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/TOD1
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/directxmath/include
    ${SDL2_INCLUDE_DIRS}
    ${GL_INCLUDE_DIRS}
)
target_compile_options(tod_gfx_opengl PRIVATE ${SDL2_CFLAGS_OTHER} ${GL_CFLAGS_OTHER})

# Engine-facing Linux GfxInternal adapter. It forwards the current supported
# state/clear/present surface to GfxInternal_OGL; framebuffer command execution
# is still an explicit stub until the scene renderer is ported.
add_library(tod_engine_renderer OBJECT platform/linux/GfxInternal_Engine_Linux.cpp)
target_compile_options(tod_engine_renderer PRIVATE ${SDL2_CFLAGS_OTHER} ${GL_CFLAGS_OTHER})
target_include_directories(tod_engine_renderer PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/TOD1
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/directxmath/include
    ${SDL2_INCLUDE_DIRS}
    ${GL_INCLUDE_DIRS}
)

add_executable(gfx_smoke
    gfx/main_gfx_linux.cpp
    gfx/GfxInternal_OGL.cpp
    gfx/Texture_OGL.cpp
    gfx/MeshBuffer_OGL.cpp
)
target_include_directories(gfx_smoke PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/TOD1
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/directxmath/include
    ${SDL2_INCLUDE_DIRS}
    ${GL_INCLUDE_DIRS}
)
target_compile_options(gfx_smoke PRIVATE ${SDL2_CFLAGS_OTHER} ${GL_CFLAGS_OTHER})
target_link_directories(gfx_smoke PRIVATE ${SDL2_LIBRARY_DIRS} ${GL_LIBRARY_DIRS})
target_link_libraries(gfx_smoke PRIVATE ${SDL2_LIBRARIES} ${GL_LIBRARIES})

# Step 5: SDL2 audio and input wrappers.
add_library(tod_audio OBJECT audio/Audio_Linux.cpp)
target_include_directories(tod_audio PRIVATE ${SDL2_INCLUDE_DIRS})
target_compile_options(tod_audio PRIVATE ${SDL2_CFLAGS_OTHER})

add_library(tod_input OBJECT
    input/InputKeyboard_Linux.cpp
    input/InputMouse_Linux.cpp
    input/InputGamepad_Linux.cpp
    input/InputGameController_Linux.cpp
)
target_include_directories(tod_input PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/TOD1
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/directxmath/include
    ${SDL2_INCLUDE_DIRS}
)
target_compile_options(tod_input PRIVATE ${SDL2_CFLAGS_OTHER})

add_executable(audio_smoke audio/audio_smoke.cpp audio/Audio_Linux.cpp)
target_include_directories(audio_smoke PRIVATE ${SDL2_INCLUDE_DIRS})
target_compile_options(audio_smoke PRIVATE ${SDL2_CFLAGS_OTHER})
target_link_directories(audio_smoke PRIVATE ${SDL2_LIBRARY_DIRS})
target_link_libraries(audio_smoke PRIVATE ${SDL2_LIBRARIES})

add_executable(pcm_smoke audio/pcm_smoke.cpp audio/Audio_Linux.cpp)
target_include_directories(pcm_smoke PRIVATE ${SDL2_INCLUDE_DIRS})
target_compile_options(pcm_smoke PRIVATE ${SDL2_CFLAGS_OTHER})
target_link_directories(pcm_smoke PRIVATE ${SDL2_LIBRARY_DIRS})
target_link_libraries(pcm_smoke PRIVATE ${SDL2_LIBRARIES})

add_executable(stream_smoke
    audio/stream_smoke.cpp
    audio/AudioStream_Linux.cpp
    audio/Audio_Linux.cpp
)
target_include_directories(stream_smoke PRIVATE
    ${SDL2_INCLUDE_DIRS}
    ${AVCODEC_INCLUDE_DIRS} ${AVFORMAT_INCLUDE_DIRS}
    ${AVUTIL_INCLUDE_DIRS} ${SWR_INCLUDE_DIRS}
)
target_compile_options(stream_smoke PRIVATE
    ${SDL2_CFLAGS_OTHER} ${AVCODEC_CFLAGS_OTHER} ${AVFORMAT_CFLAGS_OTHER}
    ${AVUTIL_CFLAGS_OTHER} ${SWR_CFLAGS_OTHER})
target_link_directories(stream_smoke PRIVATE
    ${SDL2_LIBRARY_DIRS} ${AVCODEC_LIBRARY_DIRS} ${AVFORMAT_LIBRARY_DIRS}
    ${AVUTIL_LIBRARY_DIRS} ${SWR_LIBRARY_DIRS})
target_link_libraries(stream_smoke PRIVATE
    ${SDL2_LIBRARIES} ${AVCODEC_LIBRARIES} ${AVFORMAT_LIBRARIES}
    ${AVUTIL_LIBRARIES} ${SWR_LIBRARIES})

add_executable(gamepad_smoke input/gamepad_smoke.cpp input/InputGamepad_Linux.cpp)
target_include_directories(gamepad_smoke PRIVATE ${SDL2_INCLUDE_DIRS})
target_compile_options(gamepad_smoke PRIVATE ${SDL2_CFLAGS_OTHER})
target_link_directories(gamepad_smoke PRIVATE ${SDL2_LIBRARY_DIRS})
target_link_libraries(gamepad_smoke PRIVATE ${SDL2_LIBRARIES})

# Step 6: FFmpeg video decoder (Bink is supported by FFmpeg).
add_library(tod_video OBJECT video/Video_Linux.cpp)
target_include_directories(tod_video PRIVATE
    ${AVCODEC_INCLUDE_DIRS} ${AVFORMAT_INCLUDE_DIRS}
    ${AVUTIL_INCLUDE_DIRS} ${SWSCALE_INCLUDE_DIRS}
)
target_compile_options(tod_video PRIVATE
    ${AVCODEC_CFLAGS_OTHER} ${AVFORMAT_CFLAGS_OTHER}
    ${AVUTIL_CFLAGS_OTHER} ${SWSCALE_CFLAGS_OTHER})

add_executable(video_smoke video/video_smoke.cpp video/Video_Linux.cpp)
target_include_directories(video_smoke PRIVATE
    ${AVCODEC_INCLUDE_DIRS} ${AVFORMAT_INCLUDE_DIRS}
    ${AVUTIL_INCLUDE_DIRS} ${SWSCALE_INCLUDE_DIRS}
)
target_compile_options(video_smoke PRIVATE
    ${AVCODEC_CFLAGS_OTHER} ${AVFORMAT_CFLAGS_OTHER}
    ${AVUTIL_CFLAGS_OTHER} ${SWSCALE_CFLAGS_OTHER})
target_link_directories(video_smoke PRIVATE
    ${AVCODEC_LIBRARY_DIRS} ${AVFORMAT_LIBRARY_DIRS}
    ${AVUTIL_LIBRARY_DIRS} ${SWSCALE_LIBRARY_DIRS})
target_link_libraries(video_smoke PRIVATE
    ${AVCODEC_LIBRARIES} ${AVFORMAT_LIBRARIES}
    ${AVUTIL_LIBRARIES} ${SWSCALE_LIBRARIES})

# Step 10: feed decoded video frames into the OpenGL texture path.
add_executable(movie_smoke
    video/movie_smoke.cpp
    video/MoviePlayer_Linux.cpp
    video/Video_Linux.cpp
    gfx/GfxInternal_OGL.cpp
    gfx/Texture_OGL.cpp
    gfx/MeshBuffer_OGL.cpp
)
target_include_directories(movie_smoke PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/gfx
    ${CMAKE_CURRENT_SOURCE_DIR}/video
    ${CMAKE_CURRENT_SOURCE_DIR}/TOD1
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/directxmath/include
    ${SDL2_INCLUDE_DIRS} ${GL_INCLUDE_DIRS}
    ${AVCODEC_INCLUDE_DIRS} ${AVFORMAT_INCLUDE_DIRS}
    ${AVUTIL_INCLUDE_DIRS} ${SWSCALE_INCLUDE_DIRS}
)
target_compile_options(movie_smoke PRIVATE
    ${SDL2_CFLAGS_OTHER} ${GL_CFLAGS_OTHER}
    ${AVCODEC_CFLAGS_OTHER} ${AVFORMAT_CFLAGS_OTHER}
    ${AVUTIL_CFLAGS_OTHER} ${SWSCALE_CFLAGS_OTHER})
target_link_directories(movie_smoke PRIVATE
    ${SDL2_LIBRARY_DIRS} ${GL_LIBRARY_DIRS}
    ${AVCODEC_LIBRARY_DIRS} ${AVFORMAT_LIBRARY_DIRS}
    ${AVUTIL_LIBRARY_DIRS} ${SWSCALE_LIBRARY_DIRS})
target_link_libraries(movie_smoke PRIVATE
    ${SDL2_LIBRARIES} ${GL_LIBRARIES}
    ${AVCODEC_LIBRARIES} ${AVFORMAT_LIBRARIES}
    ${AVUTIL_LIBRARIES} ${SWSCALE_LIBRARIES})

# Later steps add targets:
#   tod_native_exe (main + game loop)
