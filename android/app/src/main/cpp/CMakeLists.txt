cmake_minimum_required(VERSION 3.20)
project(tod_android LANGUAGES C CXX)

# The compatibility layer lives at the repository root. Its CMakeLists.txt
# switches to a shared-library build when ANDROID is defined.
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../../../../compat
                 ${CMAKE_CURRENT_BINARY_DIR}/compat)
