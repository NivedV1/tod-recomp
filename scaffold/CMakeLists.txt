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

add_compile_definitions(PLATFORM_LINUX INCLUDE_FIXES)
# The decompiled code assumes 32-bit pointers and struct sizes throughout.
add_compile_options(-m32 -fpermissive -Wall -Wextra -Wno-unused-parameter -Wno-unused-variable -Wno-changes-meaning)
add_link_options(-m32)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/linux_core_sources.cmake)

add_library(tod_core OBJECT ${TOD_CORE_SOURCES})
target_include_directories(tod_core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/TOD1
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty
    ${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty/directxmath/include
)

# Later steps add these targets as the backend implementations land:
#   tod_platform (SDL2 window/events, POSIX File)
#   tod_gfx_opengl (GfxInternal_OGL)
#   tod_native_exe (main + game loop)
