file(MAKE_DIRECTORY "${WORK_DIR}")
set(object "${WORK_DIR}/asm.obj")
execute_process(COMMAND "${ULTIMA_COMPILER}" -c "${SOURCE}" -o "${object}" --cpu x86-64
  WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 60)
if(NOT "${result}" STREQUAL "0")
  message(FATAL_ERROR "Object build failed: ${out}\n${err}")
endif()
execute_process(COMMAND "${OBJDUMP}" -d "${object}" RESULT_VARIABLE result OUTPUT_VARIABLE code ERROR_VARIABLE err TIMEOUT 30)
if(NOT "${result}" STREQUAL "0")
  message(FATAL_ERROR "Disassembly failed: ${err}")
endif()
# The first two instructions must be precisely mov eax,42 and ret.
# This detects a generated prologue, spills or epilogue before the ret.
if(NOT code MATCHES "<_?naked_constant>:[^\n]*\n[^\n]*b8 2a 00 00 00[^\n]*\n[^\n]*c3[^\n]*ret")
  message(FATAL_ERROR "Expected exact naked function instructions: ${code}")
endif()
