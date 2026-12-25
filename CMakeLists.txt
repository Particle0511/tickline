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
option(TICKLINE_TSAN "Build with ThreadSanitizer" OFF)
option(TICKLINE_BUILD_TESTS "Build unit tests" ON)
option(TICKLINE_FUZZ "Build libFuzzer targets (requires clang)" OFF)

if(TICKLINE_SANITIZE AND TICKLINE_TSAN)
  message(FATAL_ERROR "TICKLINE_SANITIZE and TICKLINE_TSAN cannot be combined")
endif()

find_package(Threads REQUIRED)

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
if(TICKLINE_TSAN)
  target_compile_options(tickline_options INTERFACE -fsanitize=thread -fno-omit-frame-pointer)
  target_link_options(tickline_options INTERFACE -fsanitize=thread)
endif()

add_library(tickline INTERFACE)
target_include_directories(tickline INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(tickline INTERFACE cxx_std_20)
target_link_libraries(tickline INTERFACE tickline_options Threads::Threads)

add_subdirectory(tools)

if(TICKLINE_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(TICKLINE_FUZZ)
  add_subdirectory(fuzz)
endif()