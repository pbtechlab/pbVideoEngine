cmake_minimum_required(VERSION 3.20)

# ============================================================
# pbve_test: 基本動作確認テスト
# ============================================================
add_executable(pbve_test test_basic.cpp)

target_link_libraries(pbve_test PRIVATE pbVideoEngine)

target_include_directories(pbve_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include
)

# ============================================================
# pbve_seek_regression_test: シーク再現性リグレッションテスト
# ============================================================
add_executable(pbve_seek_regression_test test_seek_regression.cpp)

target_link_libraries(pbve_seek_regression_test PRIVATE pbVideoEngine)

target_include_directories(pbve_seek_regression_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include
)

# ============================================================
# pbve_timeline_export_test: タイムライン区間エクスポート（複数クリップ・空白は黒）
# ============================================================
add_executable(pbve_timeline_export_test test_timeline_export.cpp)

target_link_libraries(pbve_timeline_export_test PRIVATE pbVideoEngine)

target_include_directories(pbve_timeline_export_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include
)

# ============================================================
# CTest 登録
#
# テスト実行方法:
#   # ファイルなし（ファイルを要するテストは自動スキップ）
#   ctest --test-dir build_native -R pbve_basic_test -V
#
#   # テスト動画ファイルを指定して実行
#   ./build_native/tests/pbve_test /path/to/test.mp4
#   ./build_native/tests/pbve_seek_regression_test /path/to/test.mp4
#
# PBVE_TEST_VIDEO_FILE を設定するとCTestからもファイルを渡せる:
#   cmake -S . -B build_native -DPBVE_BUILD_TESTS=ON -DPBVE_TEST_VIDEO_FILE=/path/to/test.mp4
# ============================================================
include(CTest)

# テスト動画ファイルパス（オプション）
set(PBVE_TEST_VIDEO_FILE "" CACHE STRING "CTest 実行時にテストへ渡す動画ファイルパス")

if(PBVE_TEST_VIDEO_FILE STREQUAL "")
    # ファイル未指定: ファイルを要するテストはスキップされる
    add_test(NAME pbve_basic_test COMMAND pbve_test)
    add_test(NAME pbve_seek_regression_test COMMAND pbve_seek_regression_test)
    add_test(NAME pbve_timeline_export_test COMMAND pbve_timeline_export_test)
else()
    # ファイル指定あり: コマンドライン引数としてパスを渡す
    add_test(NAME pbve_basic_test COMMAND pbve_test "${PBVE_TEST_VIDEO_FILE}")
    add_test(NAME pbve_seek_regression_test COMMAND pbve_seek_regression_test "${PBVE_TEST_VIDEO_FILE}")
    add_test(NAME pbve_timeline_export_test COMMAND pbve_timeline_export_test "${PBVE_TEST_VIDEO_FILE}")
endif()
