cmake_minimum_required(VERSION 3.21)
project(itchbook VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
option(ITCHBOOK_NATIVE   "Compile with -march=native"                        OFF)
option(ITCHBOOK_LATENCY  "Enable per-message rdtsc latency instrumentation"  OFF)
option(ITCHBOOK_TESTS    "Build unit tests"                                   ON)
set(ITCHBOOK_SANITIZER "" CACHE STRING "Sanitizer set: '', 'asan' (ASan+UBSan) or 'tsan'")
set_property(CACHE ITCHBOOK_SANITIZER PROPERTY STRINGS "" asan tsan)

# ---------------------------------------------------------------------------
# Common flags (applied via an INTERFACE target so they don't leak to deps)
# ---------------------------------------------------------------------------
add_library(itchbook_flags INTERFACE)

target_compile_options(itchbook_flags INTERFACE
  -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
  -Wnon-virtual-dtor -Wold-style-cast -Wcast-align -Woverloaded-virtual)

if(ITCHBOOK_NATIVE)
  include(CheckCXXCompilerFlag)
  check_cxx_compiler_flag(-march=native ITCHBOOK_HAS_MARCH_NATIVE)
  if(ITCHBOOK_HAS_MARCH_NATIVE)
    target_compile_options(itchbook_flags INTERFACE -march=native)
  else()
    message(WARNING "-march=native not supported by this compiler; ignoring")
  endif()
endif()

if(ITCHBOOK_LATENCY)
  target_compile_definitions(itchbook_flags INTERFACE ITCHBOOK_LATENCY=1)
endif()

if(ITCHBOOK_SANITIZER STREQUAL "asan")
  set(_san -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
elseif(ITCHBOOK_SANITIZER STREQUAL "tsan")
  set(_san -fsanitize=thread -fno-omit-frame-pointer)
elseif(NOT ITCHBOOK_SANITIZER STREQUAL "")
  message(FATAL_ERROR "Unknown ITCHBOOK_SANITIZER='${ITCHBOOK_SANITIZER}'")
endif()
if(_san)
  target_compile_options(itchbook_flags INTERFACE ${_san})
  target_link_options(itchbook_flags INTERFACE ${_san})
endif()

# ---------------------------------------------------------------------------
# Core library (header-only)
# ---------------------------------------------------------------------------
add_library(itchbook INTERFACE)
add_library(itchbook::itchbook ALIAS itchbook)
target_include_directories(itchbook INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(itchbook INTERFACE cxx_std_20)

find_package(Threads REQUIRED)
target_link_libraries(itchbook INTERFACE Threads::Threads)

# ---------------------------------------------------------------------------
# Executables
# ---------------------------------------------------------------------------
add_executable(replay apps/replay.cpp)
target_link_libraries(replay PRIVATE itchbook itchbook_flags)

add_executable(book_stats apps/book_stats.cpp)
target_link_libraries(book_stats PRIVATE itchbook itchbook_flags)

add_executable(bench_queue apps/bench_queue.cpp)
target_link_libraries(bench_queue PRIVATE itchbook itchbook_flags)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(ITCHBOOK_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
