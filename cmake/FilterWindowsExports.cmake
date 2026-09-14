if(NOT DEFINED DEF_FILE OR NOT DEFINED OBJECTS_FILE OR
   NOT EXISTS "${OBJECTS_FILE}")
    message(FATAL_ERROR
        "Export generation inputs were not found: DEF=${DEF_FILE}, OBJECTS=${OBJECTS_FILE}")
endif()

# CMakeが追加する自動export PRE_LINK処理との登録順は、単体ビルドと
# add_subdirectory利用時で異なる。順序に依存しないよう、同じ内部コマンドと
# objects.txtを使ってここで先に.defを生成する。後続の自動処理は既存.defを維持する。
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E __create_def "${DEF_FILE}" "${OBJECTS_FILE}"
    RESULT_VARIABLE create_result
)
if(NOT create_result EQUAL 0 OR NOT EXISTS "${DEF_FILE}")
    message(FATAL_ERROR "Failed to generate exports.def: ${DEF_FILE}")
endif()

file(STRINGS "${DEF_FILE}" export_lines)
set(filtered "")
set(removed 0)
foreach(line IN LISTS export_lines)
    string(STRIP "${line}" symbol)
    if(symbol STREQUAL "==")
        math(EXPR removed "${removed} + 1")
    else()
        string(APPEND filtered "${line}\n")
    endif()
endforeach()

file(WRITE "${DEF_FILE}" "${filtered}")
if(removed GREATER 0)
    message(STATUS "Removed ${removed} invalid GUID operator export(s) from ${DEF_FILE}")
endif()
