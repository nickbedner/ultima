execute_process(COMMAND "${TEST_EXE}" "${MODE}"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE report)
if(NOT "${result}" STREQUAL "0")
        message(FATAL_ERROR "Driver profile fixture failed (${result}):\n${output}\n${report}")
endif()
if(MODE STREQUAL "json")
        set(required "\"version\":1" "\"kind\":\"compile_profile\"" "\"mode\":\"check\""
                "\"stages\":{" "\"detail\":{" "\"comptime_steps\":42" "\"arenas\":{" "\"driver_storage\":{\"allocations\":1"
                "\"object_cache_temporary\":{\"allocations\":1" "\"identifiers\":{\"requests\":7,\"unique\":3" "\"object_cache\":{\"status\":\"hit\",\"stored\":true")
elseif(MODE STREQUAL "text")
        set(required "Compilation profile (check, wall time):" "Included detail (not additive):"
                "comptime budget units: 42" "driver_storage arena: 1 allocations" "object_cache_temporary arena: 1 allocations" "identifiers: 7 requests, 3 unique"
                "object cache: hit, stored")
else()
        message(FATAL_ERROR "Unexpected profile test mode: ${MODE}")
endif()
foreach(fragment IN LISTS required)
        string(FIND "${report}" "${fragment}" pos)
        if(pos EQUAL -1)
                message(FATAL_ERROR "Missing profile field '${fragment}':\n${report}")
        endif()
endforeach()
