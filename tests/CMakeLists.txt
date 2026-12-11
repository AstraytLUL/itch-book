include(FetchContent)
# DOWNLOAD_EXTRACT_TIMESTAMP only exists in CMake >= 3.24; older versions would read it as a URL.
set(_gtest_download_opts "")
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
  set(_gtest_download_opts DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
endif()
FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
  ${_gtest_download_opts})
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

include(GoogleTest)

# itchbook_add_test(<name> <source> [LABELS label])  (default label: unit)
function(itchbook_add_test name src)
  cmake_parse_arguments(ARG "" "" "LABELS" ${ARGN})
  add_executable(${name} ${src})
  target_link_libraries(${name} PRIVATE itchbook itchbook_flags GTest::gtest_main)
  if(NOT ARG_LABELS)
    set(ARG_LABELS unit)
  endif()
  # One label per test: gtest_discover_tests splits list-valued properties.
  list(GET ARG_LABELS 0 _label)
  gtest_discover_tests(${name} PROPERTIES LABELS ${_label})
endfunction()

itchbook_add_test(test_itch_messages  test_itch_messages.cpp)
itchbook_add_test(test_parser         test_parser.cpp)
itchbook_add_test(test_baseline_book  test_baseline_book.cpp)
itchbook_add_test(test_fast_book      test_fast_book.cpp)
itchbook_add_test(test_flat_hash      test_flat_hash.cpp)
itchbook_add_test(test_histogram      test_histogram.cpp)
itchbook_add_test(test_spsc_queue     test_spsc_queue.cpp  LABELS concurrency)
itchbook_add_test(test_differential   test_differential.cpp LABELS differential)
