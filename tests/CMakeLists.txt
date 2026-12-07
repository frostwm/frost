find_package(GTest REQUIRED)
include(GoogleTest)

add_executable(frost_unit_tests
    config_test.cpp
    graph_test.cpp
    scene_test.cpp
    layout_test.cpp
    animation_test.cpp
    render_test.cpp
    util_test.cpp
    listener_test.cpp
    ui_test.cpp
)

target_link_libraries(frost_unit_tests PRIVATE frost_lib GTest::gtest_main)
target_compile_options(frost_unit_tests PRIVATE -Wall -Wextra)

gtest_discover_tests(frost_unit_tests)
