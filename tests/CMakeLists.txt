cmake_minimum_required(VERSION 3.20)

add_executable(pbve_test test_basic.cpp)

target_link_libraries(pbve_test PRIVATE pbVideoEngine)

target_include_directories(pbve_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include
)

# CTest登録
include(CTest)
add_test(NAME pbve_basic_test COMMAND pbve_test)
