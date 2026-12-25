# Invoked by Ultima.cmake, not a public entry point.
foreach(name ULTIMA_EXECUTABLE ULTIMA_SOURCE ULTIMA_OBJECT ULTIMA_DEPFILE ULTIMA_OPT)
  if(NOT DEFINED ${name} OR "${${name}}" STREQUAL "")
    message(FATAL_ERROR "Missing ${name}")
  endif()
endforeach()
set(debug_args "")
if(ULTIMA_DEBUG)
  set(debug_args "${ULTIMA_DEBUG}")
endif()
# Discard old outputs before invoking: a successful compiler must emit both.
file(REMOVE "${ULTIMA_OBJECT}" "${ULTIMA_DEPFILE}")
execute_process(COMMAND "${ULTIMA_EXECUTABLE}" "${ULTIMA_OPT}" ${debug_args}
  -c "${ULTIMA_SOURCE}" -o "${ULTIMA_OBJECT}" --depfile "${ULTIMA_DEPFILE}"
  RESULT_VARIABLE result)
if(NOT "${result}" STREQUAL "0" OR NOT EXISTS "${ULTIMA_OBJECT}" OR NOT EXISTS "${ULTIMA_DEPFILE}")
  file(REMOVE "${ULTIMA_OBJECT}" "${ULTIMA_DEPFILE}")
  message(FATAL_ERROR "Ultima compilation failed (${result}): ${ULTIMA_SOURCE}")
endif()
