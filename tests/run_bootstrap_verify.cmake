cmake_minimum_required(VERSION 3.16)
# Opt-in fixed-point bootstrap verification. Never call Stage 0 here.
# A fresh directory is required; failed attempts retain their artifacts.
foreach(required IN ITEMS PROGRAM SOURCE NATIVE_LINKER RUNTIME_SOURCE HOST_LIBRARY LLVM_LIBRARY LLVM_RUNTIME FIXTURES WORK_DIR)
  if(NOT DEFINED ${required} OR NOT IS_ABSOLUTE "${${required}}")
    message(FATAL_ERROR "Missing or nonabsolute ${required}: ${${required}}")
  endif()
  if(NOT required STREQUAL "WORK_DIR" AND NOT EXISTS "${${required}}")
    message(FATAL_ERROR "Missing ${required}: ${${required}}")
  endif()
endforeach()
# Reuse the native expectations already exercised by bootstrap_compile_driver.
# Each case is exercised by every compiler generation, not just Stage 1.
set(positive_cases good pointer_places array_decay local_storage negation_context
    temporary_read offset_query record_broadcast named_layout)
set(expected_good "bootstrap compiled\n12\n")
set(expected_pointer_places "21\n8\n")
set(expected_array_decay "7\n11\n12\n13\n13\n14\n15\n")
set(expected_local_storage "42\ntrue\n")
set(expected_negation_context "-3\n-9\n2147483648\n-2147483648\n-128\n")
set(expected_temporary_read "7\n11\n20\n3\n")
set(expected_offset_query "0\n32\n36\n32\n32\n")
set(expected_record_broadcast "8\n1\n11\n22\n31\n2\n")
set(expected_named_layout "12\n1\n12\n8\ntrue\ntrue\n10\n")
set(negative_cases invalid array_decay_wrong_element temporary_record
    local_dead_invalid named_layout_narrow body tls partial)
foreach(case IN ITEMS invalid array_decay_wrong_element temporary_record local_dead_invalid named_layout_narrow)
  set(result_${case} 2)
  set(diagnostic_${case} 3)
endforeach()
set(result_body 2)
set(diagnostic_body 7)
set(result_tls 2)
set(diagnostic_tls 6)
set(result_partial 1)
set(diagnostic_partial 3)
set(required_fixtures shared.hult)
foreach(case IN LISTS positive_cases negative_cases)
  list(APPEND required_fixtures "${case}.ult")
endforeach()
foreach(fixture IN LISTS required_fixtures)
  if(NOT EXISTS "${FIXTURES}/${fixture}")
    message(FATAL_ERROR "Missing verification fixture: ${fixture}")
  endif()
endforeach()
if(EXISTS "${WORK_DIR}" OR IS_SYMLINK "${WORK_DIR}")
  message(FATAL_ERROR "Bootstrap verification directory already exists; move or remove it explicitly before retrying: ${WORK_DIR}")
endif()
file(MAKE_DIRECTORY "${WORK_DIR}/logs")
file(WRITE "${WORK_DIR}/progress.txt" "Verification started\n")

# A START without a PASS identifies the gate that failed or was interrupted.
# Keep raw streams on disk even if a child times out or CMake is interrupted.
function(gate_start label)
  file(APPEND "${WORK_DIR}/progress.txt" "START ${label}\n")
  message(STATUS "Bootstrap: ${label}")
endfunction()
function(gate_result label result)
  file(WRITE "${WORK_DIR}/logs/${label}.result.txt" "${result}\n")
endfunction()
function(gate_pass label)
  file(APPEND "${WORK_DIR}/progress.txt" "PASS ${label}\n")
endfunction()
get_filename_component(llvm_dir "${LLVM_RUNTIME}" DIRECTORY)
if(CMAKE_HOST_APPLE)
  set(ENV{DYLD_LIBRARY_PATH} "${llvm_dir}:$ENV{DYLD_LIBRARY_PATH}")
elseif(NOT CMAKE_HOST_WIN32)
  set(ENV{LD_LIBRARY_PATH} "${llvm_dir}:$ENV{LD_LIBRARY_PATH}")
endif()

function(build_next previous stage)
  set(stage_dir "${WORK_DIR}/stage${stage}")
  set(gate "build-stage${stage}")
  gate_start("${gate}")
  execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DPROGRAM=${previous}" "-DSTAGE=${stage}" "-DSOURCE=${SOURCE}"
    "-DWORK_DIR=${stage_dir}" "-DEXE_SUFFIX=${EXE_SUFFIX}"
    "-DNATIVE_LINKER=${NATIVE_LINKER}" "-DRUNTIME_SOURCE=${RUNTIME_SOURCE}"
    "-DHOST_LIBRARY=${HOST_LIBRARY}" "-DLLVM_LIBRARY=${LLVM_LIBRARY}"
    "-DLLVM_RUNTIME=${LLVM_RUNTIME}" -P "${CMAKE_CURRENT_LIST_DIR}/run_bootstrap_stage2.cmake"
    RESULT_VARIABLE result OUTPUT_FILE "${WORK_DIR}/logs/${gate}.stdout.txt"
    ERROR_FILE "${WORK_DIR}/logs/${gate}.stderr.txt" TIMEOUT 330)
  gate_result("${gate}" "${result}")
  file(READ "${WORK_DIR}/logs/${gate}.stdout.txt" out)
  file(READ "${WORK_DIR}/logs/${gate}.stderr.txt" err)
  if(NOT "${result}" STREQUAL "0")
    message(FATAL_ERROR "Bootstrap generation ${stage} failed (${result})\n${out}\n${err}")
  endif()
  message(STATUS "${out}")
  gate_pass("${gate}")
endfunction()

# Use files rather than large CMake strings for the complete compiler IR.
# Exact byte comparison is intentional: all stages compile identical source
# using the same target model, LLVM library and deterministic symbol IDs.
function(emit_ir compiler stage source label)
  set(ir "${WORK_DIR}/stage${stage}-${label}.ll")
  set(gate "stage${stage}-${label}-ir")
  gate_start("${gate}")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E env
    --unset=ULTIMA_BOOTSTRAP_OBJECT --unset=ULTIMA_BOOTSTRAP_EXECUTABLE
    --unset=ULTIMA_BOOTSTRAP_HOST_LIBRARY --unset=ULTIMA_BOOTSTRAP_LLVM_LIBRARY
    "ULTIMA_BOOTSTRAP_SOURCE=${source}" "${compiler}"
    WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE result
    OUTPUT_FILE "${ir}" ERROR_FILE "${WORK_DIR}/logs/${gate}.stderr.txt" TIMEOUT 300)
  gate_result("${gate}" "${result}")
  file(READ "${WORK_DIR}/logs/${gate}.stderr.txt" err)
  if(NOT "${result}" STREQUAL "0" OR NOT "${err}" STREQUAL "")
    message(FATAL_ERROR "Stage ${stage} ${label} IR failed (${result})\n${err}")
  endif()
  file(READ "${ir}" header LIMIT 100)
  file(STRINGS "${ir}" main REGEX "^define i64 @main\\(" LIMIT_COUNT 1)
  if(NOT "${header}" MATCHES "^; ModuleID = 'ultima'" OR "${main}" STREQUAL "")
    message(FATAL_ERROR "Stage ${stage} ${label} did not produce expected compiler IR: ${ir}")
  endif()
  if(label STREQUAL "self")
    file(STRINGS "${ir}" backend REGEX "^define .*@boot_compile_object\\(" LIMIT_COUNT 1)
    if("${backend}" STREQUAL "")
      message(FATAL_ERROR "Stage ${stage} self IR lacks the object compiler definition")
    endif()
  endif()
  file(SHA256 "${ir}" digest)
  # Compare immediately, before generating another compiler or running more cases.
  if(NOT stage EQUAL 1)
    if(NOT "${digest}" STREQUAL "${stage1_${label}_hash}")
      message(FATAL_ERROR "Bootstrap ${label} IR differs: Stage 1=${stage1_${label}_hash}, Stage ${stage}=${digest}. Compare the retained .ll files.")
    endif()
  endif()
  set(stage${stage}_${label}_hash "${digest}" PARENT_SCOPE)
  gate_pass("${gate}")
endfunction()

function(run_fixture compiler stage case)
  set(dir "${WORK_DIR}/fixture${stage}/${case}")
  file(MAKE_DIRECTORY "${dir}")
  set(exe "${dir}/program${EXE_SUFFIX}")
  set(gate "stage${stage}-${case}-link")
  gate_start("${gate}")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E env
    --unset=ULTIMA_BOOTSTRAP_OBJECT --unset=ULTIMA_BOOTSTRAP_HOST_LIBRARY --unset=ULTIMA_BOOTSTRAP_LLVM_LIBRARY
    "ULTIMA_BOOTSTRAP_SOURCE=${FIXTURES}/${case}.ult" "ULTIMA_BOOTSTRAP_EXECUTABLE=${exe}"
    "ULTIMA_BOOTSTRAP_LINKER=${NATIVE_LINKER}" "ULTIMA_BOOTSTRAP_RUNTIME=${RUNTIME_SOURCE}"
    "${compiler}" WORKING_DIRECTORY "${dir}" RESULT_VARIABLE result
    OUTPUT_FILE "${WORK_DIR}/logs/${gate}.stdout.txt"
    ERROR_FILE "${WORK_DIR}/logs/${gate}.stderr.txt" TIMEOUT 120)
  gate_result("${gate}" "${result}")
  file(READ "${WORK_DIR}/logs/${gate}.stdout.txt" out)
  file(READ "${WORK_DIR}/logs/${gate}.stderr.txt" err)
  if(NOT "${result}" STREQUAL "0" OR NOT EXISTS "${exe}" OR IS_SYMLINK "${exe}" OR IS_DIRECTORY "${exe}" OR NOT "${out}" STREQUAL "" OR NOT "${err}" STREQUAL "")
    message(FATAL_ERROR "Stage ${stage} ${case} fixture compilation failed (${result})\n${out}\n${err}")
  endif()
  file(SIZE "${exe}" bytes)
  if(bytes EQUAL 0)
    message(FATAL_ERROR "Stage ${stage} ${case} produced an empty executable")
  endif()
  gate_pass("${gate}")
  set(gate "stage${stage}-${case}-run")
  gate_start("${gate}")
  execute_process(COMMAND "${exe}" WORKING_DIRECTORY "${dir}"
    RESULT_VARIABLE result OUTPUT_FILE "${WORK_DIR}/logs/${gate}.stdout.txt"
    ERROR_FILE "${WORK_DIR}/logs/${gate}.stderr.txt" TIMEOUT 30)
  gate_result("${gate}" "${result}")
  file(READ "${WORK_DIR}/logs/${gate}.stdout.txt" out)
  file(READ "${WORK_DIR}/logs/${gate}.stderr.txt" err)
  string(REPLACE "\r\n" "\n" out "${out}")
  if(NOT "${result}" STREQUAL "0" OR NOT "${out}" STREQUAL "${expected_${case}}" OR NOT "${err}" STREQUAL "")
    message(FATAL_ERROR "Stage ${stage} ${case} compiled fixture failed (${result})\nExpected: ${expected_${case}}\nActual: ${out}\n${err}")
  endif()
  gate_pass("${gate}")
endfunction()

# Negative cases must fail in both textual and executable modes. A partial
# semantic result is not success; backend rejection must not publish output.
function(reject_fixture compiler stage case)
  set(dir "${WORK_DIR}/fixture${stage}/${case}")
  file(MAKE_DIRECTORY "${dir}")
  set(bad "${dir}/invalid${EXE_SUFFIX}")
  foreach(mode IN ITEMS ir executable)
    set(gate "stage${stage}-${case}-reject-${mode}")
    gate_start("${gate}")
    set(mode_args --unset=ULTIMA_BOOTSTRAP_OBJECT --unset=ULTIMA_BOOTSTRAP_EXECUTABLE
      --unset=ULTIMA_BOOTSTRAP_HOST_LIBRARY --unset=ULTIMA_BOOTSTRAP_LLVM_LIBRARY)
    if(mode STREQUAL "executable")
      list(APPEND mode_args "ULTIMA_BOOTSTRAP_EXECUTABLE=${bad}"
        "ULTIMA_BOOTSTRAP_LINKER=${NATIVE_LINKER}" "ULTIMA_BOOTSTRAP_RUNTIME=${RUNTIME_SOURCE}")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env ${mode_args}
      "ULTIMA_BOOTSTRAP_SOURCE=${FIXTURES}/${case}.ult" "${compiler}"
      WORKING_DIRECTORY "${dir}" RESULT_VARIABLE result
      OUTPUT_FILE "${WORK_DIR}/logs/${gate}.stdout.txt"
      ERROR_FILE "${WORK_DIR}/logs/${gate}.stderr.txt" TIMEOUT 120)
    gate_result("${gate}" "${result}")
    file(READ "${WORK_DIR}/logs/${gate}.stdout.txt" out)
    file(READ "${WORK_DIR}/logs/${gate}.stderr.txt" err)
    if(NOT "${result}" STREQUAL "${result_${case}}" OR NOT "${out}" STREQUAL "" OR NOT "${err}" MATCHES "bootstrap compile failed: stage=${diagnostic_${case}} " OR EXISTS "${bad}" OR IS_SYMLINK "${bad}")
      message(FATAL_ERROR "Stage ${stage} ${case} failed to reject invalid input cleanly in ${mode} mode (${result})\n${out}\n${err}")
    endif()
    gate_pass("${gate}")
  endforeach()
endfunction()

foreach(stage IN ITEMS 1 2 3)
  if(stage EQUAL 1)
    set(compiler "${PROGRAM}")
  else()
    # Only a fully validated generation is allowed to produce its successor.
    build_next("${compiler}" "${stage}")
    set(compiler "${WORK_DIR}/stage${stage}/UltimaBootstrapStage${stage}${EXE_SUFFIX}")
  endif()
  emit_ir("${compiler}" "${stage}" "${SOURCE}" self)
  foreach(case IN LISTS positive_cases)
    emit_ir("${compiler}" "${stage}" "${FIXTURES}/${case}.ult" "${case}")
    run_fixture("${compiler}" "${stage}" "${case}")
  endforeach()
  foreach(case IN LISTS negative_cases)
    reject_fixture("${compiler}" "${stage}" "${case}")
  endforeach()
  message(STATUS "Stage ${stage}: self IR, all positive fixture IR and native execution, all negative fixtures passed")
endforeach()
foreach(label IN ITEMS self ${positive_cases})
  if(NOT "${stage1_${label}_hash}" STREQUAL "${stage2_${label}_hash}" OR NOT "${stage2_${label}_hash}" STREQUAL "${stage3_${label}_hash}")
    message(FATAL_ERROR "Bootstrap ${label} IR differs: Stage 1=${stage1_${label}_hash}, Stage 2=${stage2_${label}_hash}, Stage 3=${stage3_${label}_hash}. Compare the retained .ll files.")
  endif()
endforeach()
list(LENGTH positive_cases positive_count)
list(LENGTH negative_cases negative_count)
# Preserve the original good-fixture hash key for existing consumers.
set(report "self-ir-sha256=${stage3_self_hash}\nfixture-ir-sha256=${stage3_good_hash}\nstages=1,2,3\npositive-fixtures=${positive_count}\nnegative-fixtures=${negative_count}\nnegative-modes=ir,executable\n")
foreach(case IN LISTS positive_cases)
  string(APPEND report "${case}-ir-sha256=${stage3_${case}_hash}\n")
endforeach()
file(APPEND "${WORK_DIR}/progress.txt" "PASS all verification gates\n")
file(WRITE "${WORK_DIR}/verified.txt.tmp" "${report}")
file(RENAME "${WORK_DIR}/verified.txt.tmp" "${WORK_DIR}/verified.txt")
message(STATUS "Verified Stage 1 -> Stage 2 -> Stage 3 fixed point (self and ${positive_count} fixture IR files); every stage ran ${positive_count} native fixtures and rejected ${negative_count} negative fixtures in both modes. Self IR SHA256: ${stage3_self_hash}")
