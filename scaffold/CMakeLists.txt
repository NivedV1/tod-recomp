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

# Step 3: SDL2 platform layer + POSIX file helpers.
find_package(PkgConfig REQUIRED)
# The whole tree is built with -m32, so query the 32-bit SDL2 installation.
find_program(SDL2_I686_PKG_CONFIG i686-linux-gnu-pkg-config)
if(SDL2_I686_PKG_CONFIG)
    set(PKG_CONFIG_EXECUTABLE ${SDL2_I686_PKG_CONFIG})
endif()
pkg_check_modules(SDL2 REQUIRED sdl2)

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

add_executable(tod_smoke platform/linux/main_linux.cpp platform/linux/Platform_Linux.cpp)
target_include_directories(tod_smoke PRIVATE ${SDL2_INCLUDE_DIRS})
target_compile_options(tod_smoke PRIVATE ${SDL2_CFLAGS_OTHER})
target_link_directories(tod_smoke PRIVATE ${SDL2_LIBRARY_DIRS})
target_link_libraries(tod_smoke PRIVATE ${SDL2_LIBRARIES})

# Later steps add these targets as the backend implementations land:
#   tod_gfx_opengl (GfxInternal_OGL)
#   tod_native_exe (main + game loop)
