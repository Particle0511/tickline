cmake_minimum_required(VERSION 3.20)
project(tickline VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(TICKLINE_WERROR "Treat warnings as errors" ON)
option(TICKLINE_SANITIZE "Build with AddressSanitizer + UBSan" OFF)
option(TICKLINE_BUILD_TESTS "Build unit tests" ON)

# Warnings and sanitizer flags shared by all our own targets.
add_library(tickline_options INTERFACE)
target_compile_options(tickline_options INTERFACE
  -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion)
if(TICKLINE_WERROR)
  target_compile_options(tickline_options INTERFACE -Werror)
endif()
if(TICKLINE_SANITIZE)
  target_compile_options(tickline_options INTERFACE
    -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(tickline_options INTERFACE -fsanitize=address,undefined)
endif()

# The library. Header-only for now; it becomes a compiled library later.
add_library(tickline INTERFACE)
target_include_directories(tickline INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(tickline INTERFACE cxx_std_20)
target_link_libraries(tickline INTERFACE tickline_options)

if(TICKLINE_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()