# Assert a compiler diagnostic includes filename, location, source and caret.
foreach(name IN ITEMS ULTIMA_COMPILER ULTIMA_SOURCE EXPECTED WORK_DIR)
  if(NOT DEFINED ${name})
    message(FATAL_ERROR "Missing ${name}")
  endif()
endforeach()
file(MAKE_DIRECTORY "${WORK_DIR}")
file(REMOVE "${WORK_DIR}/main.obj" "${WORK_DIR}/hello.exe" "${WORK_DIR}/hello")
execute_process(
  COMMAND "${ULTIMA_COMPILER}" --check "${ULTIMA_SOURCE}"
  WORKING_DIRECTORY "${WORK_DIR}"
  RESULT_VARIABLE status
  OUTPUT_VARIABLE out
  ERROR_VARIABLE err
  TIMEOUT 15)
if("${status}" STREQUAL "0")
  message(FATAL_ERROR "Invalid program unexpectedly accepted:\n${out}\n${err}")
endif()
string(FIND "${err}" "${ULTIMA_SOURCE}" filename_found)
if(filename_found EQUAL -1)
  message(FATAL_ERROR "Missing source filename in diagnostic:\n${err}")
endif()
file(STRINGS "${EXPECTED}" expected_fragments)
foreach(fragment IN LISTS expected_fragments)
  string(FIND "${err}" "${fragment}" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "Missing fragment: [${fragment}]\nActual:\n${err}")
  endif()
endforeach()
foreach(path IN ITEMS main.obj hello.exe hello)
  if(EXISTS "${WORK_DIR}/${path}")
    message(FATAL_ERROR "--check unexpectedly created ${path}")
  endif()
endforeach()
