# Native Ultima object integration for CMake 3.21+ (Ninja / Makefiles).
# Use after project(), with a native C/C++/Swift linker language enabled.
include_guard(GLOBAL)

function(_ultima_require_native)
  if(CMAKE_VERSION VERSION_LESS 3.21)
    message(FATAL_ERROR "Ultima integration requires CMake 3.21 or newer")
  endif()
  if(NOT CMAKE_GENERATOR MATCHES "^(Ninja( Multi-Config)?|.*Makefiles)$")
    message(FATAL_ERROR "Ultima integration currently supports Ninja and Makefiles generators only")
  endif()
  if(CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR "Ultima currently emits native objects; cross-compilation is unsupported")
  endif()
  if(APPLE AND CMAKE_OSX_ARCHITECTURES)
    list(LENGTH CMAKE_OSX_ARCHITECTURES count)
    if(NOT count EQUAL 1 OR NOT CMAKE_OSX_ARCHITECTURES STREQUAL CMAKE_HOST_SYSTEM_PROCESSOR)
      message(FATAL_ERROR "Ultima requires the host macOS architecture, not a universal or cross-architecture build")
    endif()
  endif()
endfunction()

function(_ultima_absolute_file result value)
  if("${value}" MATCHES "\\$<" OR "${value}" MATCHES "[;\r\n]")
    message(FATAL_ERROR "Ultima requires a literal file path: ${value}")
  endif()
  get_filename_component(full "${value}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
  if(NOT EXISTS "${full}" OR IS_DIRECTORY "${full}")
    message(FATAL_ERROR "Ultima input file not found: ${full}")
  endif()
  set(${result} "${full}" PARENT_SCOPE)
endfunction()

# ultima_target_sources(target [COMPILER path-or-executable-target]
#                       SOURCES source.ult ... [DEPENDS extra-file ...])
# Call in the directory that creates target. CMake owns linking and scheduling.
function(ultima_target_sources target)
  _ultima_require_native()
  cmake_parse_arguments(PARSE_ARGV 1 U "" "COMPILER" "SOURCES;DEPENDS")
  if(U_UNPARSED_ARGUMENTS OR U_KEYWORDS_MISSING_VALUES OR NOT U_SOURCES)
    message(FATAL_ERROR "Usage: ultima_target_sources(target [COMPILER path-or-target] SOURCES files... [DEPENDS files...])")
  endif()
  if(NOT TARGET "${target}")
    message(FATAL_ERROR "Unknown Ultima consumer target: ${target}")
  endif()
  get_target_property(kind "${target}" TYPE)
  get_target_property(alias "${target}" ALIASED_TARGET)
  get_target_property(imported "${target}" IMPORTED)
  get_target_property(owner "${target}" SOURCE_DIR)
  if(alias OR imported OR NOT owner STREQUAL CMAKE_CURRENT_SOURCE_DIR OR
     NOT kind MATCHES "^(EXECUTABLE|STATIC_LIBRARY)$")
    message(FATAL_ERROR "Ultima sources require a local executable or static library in its declaring directory")
  endif()
  get_target_property(existing_sources "${target}" SOURCES)
  foreach(existing IN LISTS existing_sources)
    if(existing MATCHES "\\.swift$")
      message(FATAL_ERROR "Link Ultima into Swift through a native static library, not direct Swift target sources")
    endif()
  endforeach()
  if(NOT U_COMPILER)
    set(U_COMPILER "${ULTIMA_COMPILER}")
  endif()
  if(NOT U_COMPILER)
    unset(U_COMPILER)
    find_program(U_COMPILER NAMES Ultima ultima NO_CACHE REQUIRED)
  endif()
  if(TARGET "${U_COMPILER}")
    get_target_property(compiler_kind "${U_COMPILER}" TYPE)
    if(NOT compiler_kind STREQUAL "EXECUTABLE")
      message(FATAL_ERROR "Ultima COMPILER target must be an executable")
    endif()
    set(compiler "$<TARGET_FILE:${U_COMPILER}>")
    set(compiler_dependency "${U_COMPILER}")
  else()
    _ultima_absolute_file(compiler "${U_COMPILER}")
    set(compiler_dependency "${compiler}")
  endif()
  # Native objects only: no LTO, PGO, arbitrary flags or linker overrides.
  set(flags "$<IF:$<CONFIG:Debug>,-O0,$<IF:$<CONFIG:Release>,-O3,$<IF:$<CONFIG:MinSizeRel>,-Os,-Odev>>>")
  set(debug "$<$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>:-g>")
  set(extra_dependencies "")
  foreach(dep IN LISTS U_DEPENDS)
    _ultima_absolute_file(dep_full "${dep}")
    list(APPEND extra_dependencies "${dep_full}")
  endforeach()
  get_target_property(previous "${target}" ULTIMA_SOURCE_FILES)
  if(NOT previous)
    set(previous "")
  endif()
  foreach(source IN LISTS U_SOURCES)
    _ultima_absolute_file(full "${source}")
    if(NOT full MATCHES "\\.ult$")
      message(FATAL_ERROR "Ultima translation units must end in .ult: ${full}")
    endif()
    file(REAL_PATH "${full}" identity)
    if(WIN32)
      string(TOLOWER "${identity}" identity)
    endif()
    if(identity IN_LIST previous)
      message(FATAL_ERROR "Duplicate Ultima translation unit for ${target}: ${full}")
    endif()
    list(APPEND previous "${identity}")
    string(SHA256 key "${target}|${identity}")
    # Hash source identity to avoid collisions between same-named source files.
    # Separate configurations even when using Ninja Multi-Config.
    set(dir "${CMAKE_CURRENT_BINARY_DIR}/ultima-objects/$<CONFIG>")
    set(object "${dir}/${key}.obj")
    set(depfile "${object}.d")
    # Makefiles import depfiles relative to the current binary directory.
    # Emit the rule's target in that form, avoiding absolute build-path aliases.
    set(object_argument "${object}")
    if(CMAKE_GENERATOR MATCHES "Makefiles$")
      set(object_argument "ultima-objects/$<CONFIG>/${key}.obj")
    endif()
    set(stamp "${dir}/${key}.flags")
    file(GENERATE OUTPUT "${stamp}" CONTENT "${compiler}\n${flags}\n${debug}\n${extra_dependencies}\n")
    # Failed compiler calls can leave partial objects. Remove those explicitly.
    add_custom_command(OUTPUT "${object}"
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}"
      COMMAND "${CMAKE_COMMAND}"
        "-DULTIMA_EXECUTABLE=${compiler}" "-DULTIMA_SOURCE=${full}"
        "-DULTIMA_OBJECT=${object}" "-DULTIMA_DEPFILE=${depfile}"
        "-DULTIMA_OBJECT_ARGUMENT=${object_argument}"
        "-DULTIMA_OPT=${flags}" "-DULTIMA_DEBUG=${debug}"
        -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/UltimaCompile.cmake"
      DEPENDS "${full}" "${compiler_dependency}" "${stamp}" ${extra_dependencies}
              "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/UltimaCompile.cmake"
              "${CMAKE_CURRENT_FUNCTION_LIST_FILE}"
      DEPFILE "${depfile}"
      WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
      COMMENT "Compiling Ultima ${source}"
      VERBATIM)
    # The generated object is a direct linker/archive input, not a C source.
    set_source_files_properties("${object}" PROPERTIES GENERATED TRUE EXTERNAL_OBJECT TRUE)
    target_sources("${target}" PRIVATE "${object}")
    # Preserve the .ult file in the CMake codemodel for editor target discovery.
    set_source_files_properties("${full}" PROPERTIES HEADER_FILE_ONLY TRUE)
    target_sources("${target}" PRIVATE "${full}")
  endforeach()
  set_property(TARGET "${target}" PROPERTY ULTIMA_SOURCE_FILES "${previous}")
endfunction()

# Convenience wrapper for an Ultima-only native static archive. It can be
# linked into C, C++, or Swift targets using normal target_link_libraries.
function(ultima_add_library target)
  _ultima_require_native()
  if(CMAKE_C_COMPILER_LOADED)
    set(language C)
  elseif(CMAKE_CXX_COMPILER_LOADED)
    set(language CXX)
  else()
    message(FATAL_ERROR "Enable C or CXX to archive native Ultima objects")
  endif()
  add_library("${target}" STATIC)
  set_target_properties("${target}" PROPERTIES LINKER_LANGUAGE "${language}")
  ultima_target_sources("${target}" ${ARGN})
endfunction()

# Provide exactly one runtime to the final link (or through a library).
# SOURCE: matching src/runtime.c plus its original relative include directory.
# OBJECT: matching prebuilt ultima-runtime.obj, for projects without C enabled.
function(ultima_add_runtime target)
  _ultima_require_native()
  cmake_parse_arguments(PARSE_ARGV 1 U "" "SOURCE;OBJECT" "")
  if(NOT U_SOURCE AND NOT U_OBJECT AND NOT U_KEYWORDS_MISSING_VALUES)
    set(U_SOURCE "${ULTIMA_RUNTIME_SOURCE}")
    set(U_OBJECT "${ULTIMA_RUNTIME_OBJECT}")
  endif()
  if(U_UNPARSED_ARGUMENTS OR U_KEYWORDS_MISSING_VALUES OR
     (U_SOURCE AND U_OBJECT) OR (NOT U_SOURCE AND NOT U_OBJECT) OR TARGET "${target}")
    message(FATAL_ERROR "Usage: ultima_add_runtime(new_target [SOURCE runtime.c | OBJECT ultima-runtime.obj]); otherwise set exactly one of ULTIMA_RUNTIME_SOURCE or ULTIMA_RUNTIME_OBJECT")
  endif()
  if(U_SOURCE)
    if(NOT CMAKE_C_COMPILER_LOADED)
      message(FATAL_ERROR "Enable C to compile the Ultima runtime, or supply OBJECT")
    endif()
    _ultima_absolute_file(runtime "${U_SOURCE}")
    add_library("${target}" STATIC "${runtime}")
    set_target_properties("${target}" PROPERTIES C_STANDARD 23 C_STANDARD_REQUIRED TRUE
      POSITION_INDEPENDENT_CODE TRUE)
    set(scope PUBLIC)
  else()
    _ultima_absolute_file(runtime "${U_OBJECT}")
    add_library("${target}" INTERFACE)
    target_link_libraries("${target}" INTERFACE "${runtime}")
    set(scope INTERFACE)
  endif()
  if(UNIX)
    target_link_libraries("${target}" ${scope} m)
  endif()
endfunction()
