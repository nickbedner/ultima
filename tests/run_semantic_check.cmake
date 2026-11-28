# Verify that --check runs semantic analysis without creating object/exe files.
foreach(name IN ITEMS ULTIMA_COMPILER ULTIMA_SOURCE WORK_DIR)
  if(NOT DEFINED ${name})
    message(FATAL_ERROR "Missing ${name}")
  endif()
endforeach()

file(MAKE_DIRECTORY "${WORK_DIR}")
file(REMOVE "${WORK_DIR}/main.obj" "${WORK_DIR}/hello.exe" "${WORK_DIR}/hello")
execute_process(
  COMMAND "${ULTIMA_COMPILER}" --check "${ULTIMA_SOURCE}"
  WORKING_DIRECTORY "${WORK_DIR}"
  RESULT_VARIABLE result
  OUTPUT_VARIABLE output
  ERROR_VARIABLE errors
  TIMEOUT 15)

if(DEFINED EXPECTED_ERROR)
  string(CONCAT combined "${output}" "\n" "${errors}")
  if("${result}" STREQUAL "0")
    message(FATAL_ERROR "Expected semantic failure but --check succeeded")
  endif()
  string(FIND "${combined}" "${EXPECTED_ERROR}" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "Expected ${EXPECTED_ERROR}; received:\n${combined}")
  endif()
else()
  if(NOT "${result}" STREQUAL "0")
    message(FATAL_ERROR "Expected --check success:\n${output}\n${errors}")
  endif()
  string(FIND "${output}" "Semantic analysis passed" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "Missing success message:\n${output}")
  endif()
endif()

foreach(path IN ITEMS main.obj hello.exe hello)
  if(EXISTS "${WORK_DIR}/${path}")
    message(FATAL_ERROR "--check unexpectedly created ${path}")
  endif()
endforeach()
