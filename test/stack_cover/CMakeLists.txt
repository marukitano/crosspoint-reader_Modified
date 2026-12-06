add_executable(StackCoverTest StackCoverTest.cpp)

target_link_libraries(StackCoverTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(StackCoverTest)
