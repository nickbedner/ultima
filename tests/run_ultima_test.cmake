# Launch Ultima, optionally launch its resulting executable, and verify output.
# Each test has its own work directory because Ultima currently emits main.obj.

foreach(required_var IN ITEMS ULTIMA_COMPILER ULTIMA_SOURCE WORK_DIR)
  if(NOT DEFINED ${required_var})
    message(FATAL_ERROR "Missing ${required_var}")
  endif()
endforeach()

file(MAKE_DIRECTORY "${WORK_DIR}")
set(program "${WORK_DIR}/program${EXE_SUFFIX}")

set(link_args)
if(DEFINED LINK_FILE)
  list(APPEND link_args --link "${LINK_FILE}")
endif()
if(DEFINED EXTRA_LINK_FILE)
  list(APPEND link_args --link "${EXTRA_LINK_FILE}")
endif()
if(DEFINED LINK_LIBRARY)
  list(APPEND link_args --library "${LINK_LIBRARY}")
endif()

execute_process(
  COMMAND "${ULTIMA_COMPILER}" ${OPT_LEVEL} "${ULTIMA_SOURCE}" -o "${program}" ${link_args}
  WORKING_DIRECTORY "${WORK_DIR}"
  RESULT_VARIABLE compile_result
  OUTPUT_VARIABLE compile_output
  ERROR_VARIABLE compile_error
  TIMEOUT 60
  ENCODING UTF-8)

if(DEFINED EXPECTED_ERROR)
  if("${compile_result}" STREQUAL "0")
    message(FATAL_ERROR "Compilation unexpectedly succeeded for ${ULTIMA_SOURCE}")
  endif()

  string(CONCAT compiler_messages "${compile_output}" "\n" "${compile_error}")
  string(FIND "${compiler_messages}" "${EXPECTED_ERROR}" match_position)
  if(match_position EQUAL -1)
    message(FATAL_ERROR
      "Compilation failed for the wrong reason. Wanted: ${EXPECTED_ERROR}\n"
      "Exit: ${compile_result}\n${compiler_messages}")
  endif()
  message(STATUS "Correctly rejected ${ULTIMA_SOURCE}: ${EXPECTED_ERROR}")
  return()
endif()

if(NOT "${compile_result}" STREQUAL "0")
  message(FATAL_ERROR
    "Ultima failed to compile ${ULTIMA_SOURCE} (exit ${compile_result})\n"
    "${compile_output}\n${compile_error}")
endif()

if(NOT EXISTS "${program}")
  message(FATAL_ERROR "Compiler claimed success but did not create ${program}")
endif()

execute_process(
  COMMAND "${program}"
  WORKING_DIRECTORY "${WORK_DIR}"
  RESULT_VARIABLE run_result
  OUTPUT_VARIABLE actual_output
  ERROR_VARIABLE run_error
  TIMEOUT 15
  ENCODING UTF-8)

if(NOT "${run_result}" STREQUAL "0")
  message(FATAL_ERROR "Program failed (exit ${run_result})\nstdout:\n${actual_output}\nstderr:\n${run_error}")
endif()

if(NOT DEFINED EXPECTED_FILE)
  message(FATAL_ERROR "Missing EXPECTED_FILE for positive test")
endif()

file(READ "${EXPECTED_FILE}" expected_output)
string(REPLACE "\r\n" "\n" actual_output "${actual_output}")
string(REPLACE "\r\n" "\n" expected_output "${expected_output}")

if(NOT "${actual_output}" STREQUAL "${expected_output}")
  message(FATAL_ERROR
    "Wrong output from ${ULTIMA_SOURCE}\n"
    "Expected:\n${expected_output}\nActual:\n${actual_output}")
endif()

message(STATUS "Output verified: ${ULTIMA_SOURCE}")
