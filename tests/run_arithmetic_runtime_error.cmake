# A runtime failure should be intentional, not a crash or a compiler error.
foreach(var IN ITEMS ULTIMA_COMPILER ULTIMA_SOURCE WORK_DIR EXPECTED_ERROR)
  if(NOT DEFINED ${var})
    message(FATAL_ERROR "Missing ${var}")
  endif()
endforeach()
file(MAKE_DIRECTORY "${WORK_DIR}")
set(program "${WORK_DIR}/program${EXE_SUFFIX}")
execute_process(
  COMMAND "${ULTIMA_COMPILER}" ${OPT_LEVEL} "${ULTIMA_SOURCE}" -o "${program}"
  WORKING_DIRECTORY "${WORK_DIR}"
  RESULT_VARIABLE compile_result
  OUTPUT_VARIABLE compile_output
  ERROR_VARIABLE compile_error
  TIMEOUT 60)
if(NOT "${compile_result}" STREQUAL "0" OR NOT EXISTS "${program}")
  message(FATAL_ERROR "Expected to compile ${ULTIMA_SOURCE}, got ${compile_result}\n${compile_output}\n${compile_error}")
endif()
execute_process(
  COMMAND "${program}"
  WORKING_DIRECTORY "${WORK_DIR}"
  RESULT_VARIABLE run_result
  OUTPUT_VARIABLE run_output
  ERROR_VARIABLE run_error
  TIMEOUT 15)
if("${run_result}" STREQUAL "0")
  message(FATAL_ERROR "Expected runtime failure but program succeeded: ${ULTIMA_SOURCE}")
endif()
string(FIND "${run_error}" "${EXPECTED_ERROR}" position)
if(position EQUAL -1)
  message(FATAL_ERROR "Unexpected runtime failure (${run_result}): expected '${EXPECTED_ERROR}' but got: ${run_error}")
endif()
message(STATUS "Runtime failure correctly detected: ${EXPECTED_ERROR}")
