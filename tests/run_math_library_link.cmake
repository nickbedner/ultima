file(MAKE_DIRECTORY "${WORK_DIR}")
set(object "${WORK_DIR}/math_other.obj")
# SOURCE_PREFIX selects the independent source-library regression fixture paths.
if(NOT DEFINED SOURCE_PREFIX)
  set(SOURCE_PREFIX "")
endif()
execute_process(COMMAND "${ULTIMA_COMPILER}" -c "${SOURCE_DIR}/${SOURCE_PREFIX}math_library_other.ult" -o "${object}"
  WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 60)
if(NOT "${result}" STREQUAL "0" OR NOT EXISTS "${object}")
  message(FATAL_ERROR "Math library object failed: ${out}\n${err}")
endif()
set(ULTIMA_SOURCE "${SOURCE_DIR}/${SOURCE_PREFIX}math_library_main.ult")
set(LINK_FILE "${object}")
include("${CMAKE_CURRENT_LIST_DIR}/run_ultima_test.cmake")
