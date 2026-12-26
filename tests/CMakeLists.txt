include(FetchContent)
FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.zip
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

add_executable(tickline_tests
  types_test.cpp
  reference_book_test.cpp
  order_table_test.cpp
  order_book_test.cpp
  itch_test.cpp
  spsc_queue_test.cpp
  multi_book_test.cpp
  backtest_test.cpp
  fill_simulator_test.cpp)
target_link_libraries(tickline_tests PRIVATE tickline GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(tickline_tests)