#!/usr/bin/env python3
"""Consolidated Ultima compiler distribution patches 1-7.
Accepts the original baseline and known intermediate distribution states.
Run from the current repository root. --check is read-only.
Only exact source-context matches are edited; unrelated changes are preserved.
"""
import argparse
import hashlib
import os
from pathlib import Path
import stat
import tempfile

CHANGES = {'.github/workflows/ultima-compiler.yml': ('created',
                                           (('f0bac4703d0fb0340d3c317db5aa70e65447ca1b749eda2dd6fe9746f73d7073',
                                             '42494a2e1f7c3b704675457986aba4be4ef7143058f0fa06098b86f168f052b6'),
                                            'name: Ultima Compiler\n'
                                            '\n'
                                            'on:\n'
                                            '  push:\n'
                                            "    tags: ['v[0-9]*']\n"
                                            '  workflow_dispatch:\n'
                                            '    inputs:\n'
                                            '      version:\n'
                                            '        description: Archive version (without v)\n'
                                            '        required: true\n'
                                            "        default: '0.1.0-dev'\n"
                                            '        type: string\n'
                                            '\n'
                                            'permissions:\n'
                                            '  contents: read\n'
                                            '\n'
                                            'jobs:\n'
                                            '  build:\n'
                                            '    name: Build and smoke-test (${{ matrix.target }})\n'
                                            '    strategy:\n'
                                            '      fail-fast: false\n'
                                            '      matrix:\n'
                                            '        include:\n'
                                            '          - os: windows-2025\n'
                                            '            target: windows-x64\n'
                                            '          - os: ubuntu-24.04\n'
                                            '            target: linux-x64\n'
                                            '          - os: macos-26\n'
                                            '            target: macos-arm64\n'
                                            '    runs-on: ${{ matrix.os }}\n'
                                            '    timeout-minutes: 90\n'
                                            '    steps:\n'
                                            '      - uses: actions/checkout@v6.0.2\n'
                                            '        with:\n'
                                            '          persist-credentials: false\n'
                                            '      - uses: actions/setup-python@v6\n'
                                            '        with:\n'
                                            "          python-version: '3.12'\n"
                                            '      - name: Resolve compiler version\n'
                                            '        id: version\n'
                                            '        shell: pwsh\n'
                                            '        env:\n'
                                            '          MANUAL_VERSION: ${{ inputs.version }}\n'
                                            '        run: |\n'
                                            "          if ($env:GITHUB_EVENT_NAME -eq 'push') {\n"
                                            '            $version = python tools/publish_compiler_release.py '
                                            'version --tag $env:GITHUB_REF_NAME\n'
                                            '            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }\n'
                                            '          } else {\n'
                                            '            $version = $env:MANUAL_VERSION\n'
                                            '          }\n'
                                            '          if ($version -cnotmatch '
                                            "'\\A(?:0|[1-9][0-9]*)\\.(?:0|[1-9][0-9]*)\\.(?:0|[1-9][0-9]*)(?:-[A-Za-z0-9]+(?:[.-][A-Za-z0-9]+)*)?\\z') "
                                            "{ throw 'Invalid compiler version' }\n"
                                            '          "version=$version" >> $env:GITHUB_OUTPUT\n'
                                            '      - name: Configure Windows SDK and native linker\n'
                                            "        if: runner.os == 'Windows'\n"
                                            '        uses: ilammy/msvc-dev-cmd@v1\n'
                                            '        with:\n'
                                            '          arch: x64\n'
                                            '      - name: Install Linux packaging prerequisites\n'
                                            "        if: runner.os == 'Linux'\n"
                                            '        run: |\n'
                                            '          sudo apt-get update\n'
                                            '          sudo apt-get install -y ninja-build patchelf binutils '
                                            'libzstd-dev zlib1g-dev libxml2-dev libffi-dev libncurses-dev\n'
                                            '      - name: Verify host tools\n'
                                            '        run: |\n'
                                            '          cmake --version\n'
                                            '          ninja --version\n'
                                            '          python --version\n'
                                            '      - name: Run packaging unit regressions\n'
                                            '        shell: pwsh\n'
                                            '        run: |\n'
                                            "          $tests = @('test_portable_toolchain.py', "
                                            "'test_compiler_installation.py', "
                                            "'test_compiler_dependencies.py', 'test_compiler_package.py', "
                                            "'test_compiler_release_build.py', "
                                            "'test_compiler_release_publish.py')\n"
                                            '          foreach ($test in $tests) {\n'
                                            '            python -m unittest discover -s tests -p $test\n'
                                            '            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }\n'
                                            '          }\n'
                                            '      - name: Build, stage, bundle and smoke-test the compiler\n'
                                            '        shell: pwsh\n'
                                            '        env:\n'
                                            '          RELEASE_VERSION: ${{ steps.version.outputs.version '
                                            '}}\n'
                                            '          RELEASE_TARGET: ${{ matrix.target }}\n'
                                            '        run: |\n'
                                            '          python tools/build_compiler_release.py --target '
                                            '$env:RELEASE_TARGET --version $env:RELEASE_VERSION --work '
                                            "(Join-Path $env:RUNNER_TEMP 'ultima-compiler')\n"
                                            '          if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }\n'
                                            '      - name: Record verified archive checksum\n'
                                            '        shell: pwsh\n'
                                            '        env:\n'
                                            '          RELEASE_VERSION: ${{ steps.version.outputs.version '
                                            '}}\n'
                                            '          RELEASE_TARGET: ${{ matrix.target }}\n'
                                            '        run: |\n'
                                            '          python tools/publish_compiler_release.py record '
                                            "--dist (Join-Path $env:RUNNER_TEMP 'ultima-compiler/dist') "
                                            '--version $env:RELEASE_VERSION --target $env:RELEASE_TARGET\n'
                                            '          if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }\n'
                                            '      - name: Upload verified compiler archive\n'
                                            '        uses: actions/upload-artifact@v6\n'
                                            '        with:\n'
                                            '          name: ultima-${{ matrix.target }}\n'
                                            '          path: ${{ runner.temp '
                                            '}}/ultima-compiler/dist/ultima-*\n'
                                            '          if-no-files-found: error\n'
                                            '          compression-level: 0\n'
                                            '          retention-days: 14\n'
                                            '  release:\n'
                                            '    name: Publish compiler release\n'
                                            "    if: github.event_name == 'push' && github.ref_type == "
                                            "'tag'\n"
                                            '    needs: build\n'
                                            '    runs-on: ubuntu-24.04\n'
                                            '    timeout-minutes: 30\n'
                                            '    permissions:\n'
                                            '      contents: write\n'
                                            '    concurrency:\n'
                                            '      group: ultima-compiler-release-${{ github.ref_name }}\n'
                                            '      cancel-in-progress: false\n'
                                            '    steps:\n'
                                            '      - uses: actions/checkout@v6.0.2\n'
                                            '        with:\n'
                                            '          persist-credentials: false\n'
                                            '      - uses: actions/setup-python@v6\n'
                                            '        with:\n'
                                            "          python-version: '3.12'\n"
                                            '      - uses: actions/download-artifact@v5.0.0\n'
                                            '        with:\n'
                                            '          pattern: ultima-*\n'
                                            '          path: compiler-artifacts\n'
                                            '          merge-multiple: false\n'
                                            '      - name: Verify and publish the complete release\n'
                                            '        env:\n'
                                            '          GH_TOKEN: ${{ github.token }}\n'
                                            '        shell: bash\n'
                                            '        run: |\n'
                                            '          set -euo pipefail\n'
                                            '          python tools/publish_compiler_release.py publish '
                                            '--repo "$GITHUB_REPOSITORY" \\\n'
                                            '            --tag "$GITHUB_REF_NAME" --commit "$(git rev-parse '
                                            'HEAD)" \\\n'
                                            '            --artifacts compiler-artifacts --output '
                                            'compiler-release\n')),
 'CMakeLists.txt': ('contexts',
                    [['include(CTest)\n'
                      '\n'
                      'set(CMAKE_C_STANDARD 23)\n'
                      'set(CMAKE_C_STANDARD_REQUIRED ON)\n'
                      '\n'
                      '# Explicit source membership: adding an unrelated C file must not silently\n'
                      '# change the compiler executable. The runtime and build driver are separate.\n'
                      'set(ultima_lexer_sources\n',
                      'include(CTest)\n'
                      '\n'
                      'set(CMAKE_C_STANDARD 23)\n'
                      'set(CMAKE_C_STANDARD_REQUIRED ON)\n'
                      '\n'
                      'option(ULTIMA_PORTABLE_TOOLCHAIN "Resolve installed compiler and runtime paths '
                      'relative to the executable" OFF)\n'
                      '\n'
                      '# Explicit source membership: adding an unrelated C file must not silently\n'
                      '# change the compiler executable. The runtime and build driver are separate.\n'
                      'set(ultima_lexer_sources\n'],
                     ['        include/ast.h\n'
                      '        include/compiler_arena.h\n'
                      '        include/compiler_debug.h\n'
                      '        include/compiler_driver.h\n'
                      '        include/compiler_native.h\n'
                      '        src/backend/compiler_native_internal.h\n'
                      '        include/compiler_dependencies.h\n'
                      '        include/compiler_profile.h\n',
                      '        include/ast.h\n'
                      '        include/compiler_arena.h\n'
                      '        include/compiler_debug.h\n'
                      '        include/compiler_driver.h\n'
                      '        include/compiler_toolchain.h\n'
                      '        include/compiler_native.h\n'
                      '        src/backend/compiler_native_internal.h\n'
                      '        include/compiler_dependencies.h\n'
                      '        include/compiler_profile.h\n'],
                     ['# link LLVM itself. Keep its runtime and C driver settings in sync with Ultima.\n'
                      'add_executable(UltimaBuild src/driver/driver_build.c src/common/compiler_arena.c '
                      'src/driver/compiler_object_cache.c src/driver/compiler_pdb.c)\n'
                      'target_link_libraries(UltimaBuild PRIVATE ${CMAKE_DL_LIBS})\n'
                      'target_include_directories(UltimaBuild PRIVATE '
                      '"${CMAKE_CURRENT_SOURCE_DIR}/include")\n'
                      'target_compile_definitions(UltimaBuild PRIVATE\n'
                      '        ULTIMA_COMPILER_PATH="$<TARGET_FILE:Ultima>"\n'
                      '        ULTIMA_CLANG_PATH="${CMAKE_C_COMPILER}"\n'
                      '        ULTIMA_RUNTIME_PATH="${ultima_runtime_source}"\n'
                      '        ULTIMA_RUNTIME_OBJECT_PATH="${ultima_runtime_object}")\n'
                      'add_dependencies(UltimaBuild Ultima)\n'
                      '\n'
                      '\n'
                      '# Invalidate token caches automatically if the lexer or token definitions change.\n'
                      'set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS\n',
                      '# link LLVM itself. Keep its runtime and C driver settings in sync with Ultima.\n'
                      'add_executable(UltimaBuild src/driver/driver_build.c src/common/compiler_arena.c '
                      'src/driver/compiler_object_cache.c src/driver/compiler_pdb.c)\n'
                      'target_link_libraries(UltimaBuild PRIVATE ${CMAKE_DL_LIBS})\n'
                      'target_include_directories(UltimaBuild PRIVATE '
                      '"${CMAKE_CURRENT_SOURCE_DIR}/include")\n'
                      'if(NOT ULTIMA_PORTABLE_TOOLCHAIN)\n'
                      'target_compile_definitions(UltimaBuild PRIVATE\n'
                      '        ULTIMA_COMPILER_PATH="$<TARGET_FILE:Ultima>"\n'
                      '        ULTIMA_CLANG_PATH="${CMAKE_C_COMPILER}"\n'
                      '        ULTIMA_RUNTIME_PATH="${ultima_runtime_source}"\n'
                      '        ULTIMA_RUNTIME_OBJECT_PATH="${ultima_runtime_object}")\n'
                      'endif()\n'
                      'add_dependencies(UltimaBuild Ultima)\n'
                      'if(ULTIMA_PORTABLE_TOOLCHAIN)\n'
                      '        target_compile_definitions(Ultima PRIVATE ULTIMA_PORTABLE_TOOLCHAIN=1)\n'
                      '        target_compile_definitions(UltimaBuild PRIVATE ULTIMA_PORTABLE_TOOLCHAIN=1)\n'
                      'endif()\n'
                      '\n'
                      '\n'
                      '# Invalidate token caches automatically if the lexer or token definitions change.\n'
                      'set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS\n'],
                     ['# objects, including the unversioned lexer shared by frontend tests.\n'
                      'set_property(SOURCE src/frontend/token.c APPEND PROPERTY COMPILE_DEFINITIONS\n'
                      '        '
                      '"$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,Ultima>:ULTIMA_LEXER_VERSION=\\"${ultima_lexer_version}\\">")\n'
                      '\n'
                      'target_compile_definitions(Ultima PRIVATE\n'
                      '        ULTIMA_RUNTIME_PATH="${ultima_runtime_source}"\n'
                      '        ULTIMA_RUNTIME_OBJECT_PATH="${ultima_runtime_object}"\n'
                      '        ULTIMA_CLANG_PATH="${CMAKE_C_COMPILER}")\n'
                      '\n'
                      '# ---------------------------------------\n'
                      '# LLVM configuration\n'
                      '# ---------------------------------------\n',
                      '# objects, including the unversioned lexer shared by frontend tests.\n'
                      'set_property(SOURCE src/frontend/token.c APPEND PROPERTY COMPILE_DEFINITIONS\n'
                      '        '
                      '"$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,Ultima>:ULTIMA_LEXER_VERSION=\\"${ultima_lexer_version}\\">")\n'
                      '\n'
                      'if(NOT ULTIMA_PORTABLE_TOOLCHAIN)\n'
                      'target_compile_definitions(Ultima PRIVATE\n'
                      '        ULTIMA_RUNTIME_PATH="${ultima_runtime_source}"\n'
                      '        ULTIMA_RUNTIME_OBJECT_PATH="${ultima_runtime_object}"\n'
                      '        ULTIMA_CLANG_PATH="${CMAKE_C_COMPILER}")\n'
                      'endif()\n'
                      '\n'
                      '# ---------------------------------------\n'
                      '# LLVM configuration\n'
                      '# ---------------------------------------\n'],
                     ['message(STATUS "Using LLVMConfig.cmake in: ${LLVM_DIR}")\n'
                      '\n'
                      '# ---------------------------------------\n'
                      '# Windows: copy LLVM-C.dll next to Ultima.exe',
                      'message(STATUS "Using LLVMConfig.cmake in: ${LLVM_DIR}")\n'
                      '\n'
                      'if(ULTIMA_PORTABLE_TOOLCHAIN)\n'
                      '        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/UltimaInstall.cmake")\n'
                      'endif()\n'
                      '\n'
                      '# ---------------------------------------\n'
                      '# Windows: copy LLVM-C.dll next to Ultima.exe',
                      'message(STATUS "Using LLVMConfig.cmake in: ${LLVM_DIR}")\n'
                      '\n'
                      'if(ULTIMA_PORTABLE_TOOLCHAIN)\n'
                      '        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/UltimaInstall.cmake")\n'
                      '        include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/UltimaDistribution.cmake")\n'
                      'endif()\n'
                      '\n'
                      '# ---------------------------------------\n'
                      '# Windows: copy LLVM-C.dll next to Ultima.exe'],
                     ['find_package(LLVM REQUIRED CONFIG)\n\ntarget_include_directories(Ultima PRIVATE',
                      'find_package(LLVM REQUIRED CONFIG)\n'
                      '\n'
                      '# Unix LLVM distributions may export the C API through the monolithic LLVM\n'
                      '# shared library rather than a separate LLVM-C target. Retain the existing\n'
                      '# target name internally so the dependency manifest and link rules agree.\n'
                      'if(ULTIMA_PORTABLE_TOOLCHAIN)\n'
                      '        if(UNIX AND NOT TARGET LLVM-C AND TARGET LLVM)\n'
                      '                get_target_property(ultima_llvm_kind LLVM TYPE)\n'
                      '                if(ultima_llvm_kind STREQUAL "SHARED_LIBRARY")\n'
                      '                        add_library(LLVM-C ALIAS LLVM)\n'
                      '                endif()\n'
                      '        endif()\n'
                      '        if(NOT TARGET LLVM-C)\n'
                      '                message(FATAL_ERROR "Portable toolchain requires a shared LLVM C API '
                      'target (LLVM-C or Unix LLVM)")\n'
                      '        endif()\n'
                      '        get_target_property(ultima_llvm_kind LLVM-C TYPE)\n'
                      '        if(NOT ultima_llvm_kind STREQUAL "SHARED_LIBRARY")\n'
                      '                message(FATAL_ERROR "Portable toolchain requires a shared LLVM '
                      'library, not a static archive")\n'
                      '        endif()\n'
                      '        unset(ultima_llvm_kind)\n'
                      'endif()\n'
                      '\n'
                      'target_include_directories(Ultima PRIVATE']]),
 'README.md': ('contexts',
               [['## License\n\n[MIT](LICENSE)',
                 '## Compiler installation\n'
                 '\n'
                 'See [compiler installation](docs/compiler-installation.md) for building and\n'
                 'staging a relocatable compiler and its standard library. The staging layout\n'
                 'requires the matching native toolchain dependencies before distribution.\n'
                 '\n'
                 '## License\n'
                 '\n'
                 '[MIT](LICENSE)',
                 '## Building the compiler from source\n'
                 '\n'
                 'See [compiler installation](docs/compiler-installation.md#build-and-stage)\n'
                 'for source builds and [native compiler '
                 'CI](docs/compiler-installation.md#native-compiler-ci)\n'
                 'for building and validating release archives.\n'
                 '\n'
                 '## License\n'
                 '\n'
                 '[MIT](LICENSE)'],
                ['## 👋 Hello, world\n',
                 '## Download Ultima\n'
                 '\n'
                 'Get the prebuilt production compiler from [GitHub '
                 'Releases](https://github.com/nickbedner/ultima/releases).\n'
                 'Choose a compiler release tagged `v<version>` (not an editor `vscode-v` release),\n'
                 'and download the archive for your platform:\n'
                 '\n'
                 '| Platform | Archive suffix |\n'
                 '| --- | --- |\n'
                 '| Windows x64 | `windows-x64.zip` |\n'
                 '| Linux x64 | `linux-x64.tar.gz` |\n'
                 '| macOS (Apple Silicon) | `macos-arm64.tar.gz` |\n'
                 '\n'
                 'Extract the entire `ultima/` directory and follow the\n'
                 '[installation and first-program guide](docs/compiler-installation.md).\n'
                 'The distribution includes `Ultima`, `UltimaBuild`, LLVM, Clang, the runtime\n'
                 'and standard library. Native system libraries and SDK/linker tools are still\n'
                 'required. The VS Code extension is optional and is not part of the compiler\n'
                 'archive. Intel macOS is not in the initial release matrix. If no compiler\n'
                 'release is listed yet, build from source using the same guide.\n'
                 '\n'
                 '## 👋 Hello, world\n']]),
 'cmake/ScanCompilerDependencies.cmake': ('created',
                                          (('1e307443be21f6ab080b38b16281b60722c61bf4dc39c59db2e0aa96c7c8bfc7',),
                                           '# Native dependency scan. Invoked in script mode by the bundle '
                                           'builder.\n'
                                           'cmake_minimum_required(VERSION 3.21)\n'
                                           'include("${scan_input}")\n'
                                           'if(WIN32)\n'
                                           '  set(pre_excludes "^api-ms-win-" "^ext-ms-win-")\n'
                                           'elseif(APPLE)\n'
                                           '  # Modern macOS system libraries may exist only in the dyld '
                                           'shared cache.\n'
                                           '  set(pre_excludes "^/usr/lib/" "^/System/Library/")\n'
                                           'else()\n'
                                           '  set(pre_excludes "^linux-vdso")\n'
                                           'endif()\n'
                                           'if(scan_objdump)\n'
                                           '  set(CMAKE_GET_RUNTIME_DEPENDENCIES_TOOL objdump)\n'
                                           '  set(CMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND "${scan_objdump}")\n'
                                           'endif()\n'
                                           'file(GET_RUNTIME_DEPENDENCIES\n'
                                           '  EXECUTABLES ${scan_executables}\n'
                                           '  LIBRARIES ${scan_libraries}\n'
                                           '  DIRECTORIES ${scan_directories}\n'
                                           '  PRE_EXCLUDE_REGEXES ${pre_excludes}\n'
                                           '  RESOLVED_DEPENDENCIES_VAR resolved\n'
                                           '  UNRESOLVED_DEPENDENCIES_VAR unresolved\n'
                                           '  CONFLICTING_DEPENDENCIES_PREFIX conflicts)\n'
                                           'if(unresolved OR conflicts_FILENAMES)\n'
                                           '  message(FATAL_ERROR "Unresolved dependencies: ${unresolved}; '
                                           'conflicting names: ${conflicts_FILENAMES}")\n'
                                           'endif()\n'
                                           'list(SORT resolved)\n'
                                           'string(REPLACE ";" "\\n" lines "${resolved}")\n'
                                           'file(WRITE "${scan_output}" "${lines}\\n")\n')),
 'cmake/UltimaDistribution.cmake': ('created',
                                    (('e0dc2df026fea9e8eed64c075fe977ff9064a8b78a2f7c69fe58a0105b5689e3',),
                                     '# Keep build-tree tools working with their original RPATH. Only the '
                                     'installed\n'
                                     '# compiler uses the package-relative lookup; the bundle builder '
                                     'handles the\n'
                                     "# redistributable libraries and Clang's own load commands separately.\n"
                                     'if(APPLE)\n'
                                     '  set_target_properties(Ultima UltimaBuild PROPERTIES\n'
                                     '    INSTALL_RPATH "@loader_path/../lib" INSTALL_RPATH_USE_LINK_PATH '
                                     'FALSE)\n'
                                     'elseif(UNIX)\n'
                                     '  set_target_properties(Ultima UltimaBuild PROPERTIES\n'
                                     '    INSTALL_RPATH "$ORIGIN/../lib" INSTALL_RPATH_USE_LINK_PATH FALSE)\n'
                                     'endif()\n'
                                     '\n'
                                     '# Prefer the Clang belonging to the selected LLVM package (Apple Clang '
                                     'may\n'
                                     '# otherwise have a different LLVM version). Allow explicit native '
                                     'override.\n'
                                     'set(ultima_distribution_clang '
                                     '"${LLVM_TOOLS_BINARY_DIR}/clang${CMAKE_EXECUTABLE_SUFFIX}")\n'
                                     'if(NOT EXISTS "${ultima_distribution_clang}")\n'
                                     '  set(ultima_distribution_clang "${CMAKE_C_COMPILER}")\n'
                                     'endif()\n'
                                     'set(ULTIMA_DISTRIBUTION_CLANG "${ultima_distribution_clang}" CACHE '
                                     'FILEPATH\n'
                                     '  "Clang executable matching the LLVM-C library for distribution")\n'
                                     'get_filename_component(ultima_distribution_tools '
                                     '"${ULTIMA_DISTRIBUTION_CLANG}" DIRECTORY)\n'
                                     'if(IS_DIRECTORY "${LLVM_TOOLS_BINARY_DIR}")\n'
                                     '  set(ultima_distribution_tools "${LLVM_TOOLS_BINARY_DIR}")\n'
                                     'endif()\n'
                                     '# Internal build metadata, never installed. Preserve the exact '
                                     "configuration's\n"
                                     '# compiler and DLL/shared-library locations without searching the host '
                                     'PATH.\n'
                                     'file(GENERATE OUTPUT '
                                     '"${CMAKE_CURRENT_BINARY_DIR}/ultima-distribution-$<CONFIG>.txt"\n'
                                     '  CONTENT '
                                     '"$<TARGET_FILE:Ultima>\\n$<TARGET_FILE:UltimaBuild>\\n${ULTIMA_DISTRIBUTION_CLANG}\\n$<TARGET_FILE:LLVM-C>\\n${ultima_distribution_tools}\\n${LLVM_PACKAGE_VERSION}\\n")\n'
                                     'unset(ultima_distribution_clang)\n'
                                     'unset(ultima_distribution_tools)\n')),
 'cmake/UltimaInstall.cmake': ('created',
                               (('058a798e2dce95f6387f7d87c2fd0238acef1a9a07a19b7135d9f58730a87084',
                                 'a5c333ea15ee4068cf83974ad0a3850a469bbc89d1744a557185c1a674fd44e2'),
                                '# The portable driver uses these fixed paths relative to bin/. Keep the\n'
                                '# package layout independent of host-specific GNUInstallDirs defaults.\n'
                                '# LLVM dependencies are assembled separately by '
                                'tools/bundle_compiler_dependencies.py.\n'
                                'get_filename_component(ultima_install_source "${CMAKE_CURRENT_LIST_DIR}/.." '
                                'ABSOLUTE)\n'
                                '\n'
                                'install(TARGETS Ultima UltimaBuild\n'
                                '        RUNTIME DESTINATION bin COMPONENT UltimaToolchain)\n'
                                'install(FILES "${ultima_runtime_object}"\n'
                                '        DESTINATION lib/ultima COMPONENT UltimaToolchain)\n'
                                'install(FILES "${ultima_install_source}/src/runtime.c"\n'
                                '        DESTINATION lib/ultima/src COMPONENT UltimaToolchain)\n'
                                'install(FILES\n'
                                '        "${ultima_install_source}/include/ultima_base.h"\n'
                                '        "${ultima_install_source}/include/cpu_features.h"\n'
                                '        DESTINATION lib/ultima/include COMPONENT UltimaToolchain)\n'
                                '\n'
                                "# Preserve the source library's layout, including native interoperability\n"
                                '# sources and compatibility headers. Do not install build or editor files.\n'
                                'install(FILES\n'
                                '        "${ultima_install_source}/lib/camera_math.hult"\n'
                                '        "${ultima_install_source}/lib/math.hult"\n'
                                '        "${ultima_install_source}/lib/math_canonical.hult"\n'
                                '        "${ultima_install_source}/lib/math_legacy.hult"\n'
                                '        "${ultima_install_source}/lib/matrix_algorithms.hult"\n'
                                '        "${ultima_install_source}/lib/matrix_camera.hult"\n'
                                '        "${ultima_install_source}/lib/matrix_compat.hult"\n'
                                '        "${ultima_install_source}/lib/matrix_math.hult"\n'
                                '        "${ultima_install_source}/lib/matrix_types.hult"\n'
                                '        "${ultima_install_source}/lib/memory.c"\n'
                                '        "${ultima_install_source}/lib/memory.h"\n'
                                '        "${ultima_install_source}/lib/thread.c"\n'
                                '        "${ultima_install_source}/lib/thread.h"\n'
                                '        "${ultima_install_source}/lib/thread.hult"\n'
                                '        "${ultima_install_source}/lib/vector_aliases.hult"\n'
                                '        "${ultima_install_source}/lib/vector_geometry.hult"\n'
                                '        "${ultima_install_source}/lib/vector_math.hult"\n'
                                '        DESTINATION lib/ultima/lib COMPONENT UltimaToolchain)\n'
                                'install(FILES "${ultima_install_source}/LICENSE"\n'
                                '        DESTINATION . COMPONENT UltimaToolchain)\n'
                                'install(FILES "${ultima_install_source}/docs/compiler-installation.md"\n'
                                '        DESTINATION share/doc/ultima COMPONENT UltimaToolchain)\n'
                                'install(FILES "${ultima_install_source}/examples/release_hello.ult"\n'
                                '        DESTINATION share/doc/ultima RENAME hello.ult COMPONENT '
                                'UltimaToolchain)\n'
                                'unset(ultima_install_source)\n')),
 'docs/compiler-distribution.md': ('created',
                                   (('1d6474970557ea5741a1e55376b6ed2a4680249e28dac1bf2ef3403401f0e7b5',),
                                    '# Compiler distribution\n'
                                    '\n'
                                    'The production compiler (`Ultima`) and multi-unit driver '
                                    '(`UltimaBuild`) can\n'
                                    'be built in relocatable mode using `-DULTIMA_PORTABLE_TOOLCHAIN=ON` at '
                                    'CMake\n'
                                    'configure time. Ordinary development builds retain their configured '
                                    'paths.\n'
                                    'This option is the basis of the standalone distribution, not an '
                                    'installer.\n'
                                    '\n'
                                    'The distribution uses this directory layout (add `.exe` on Windows):\n'
                                    '\n'
                                    '```text\n'
                                    'ultima/\n'
                                    '  bin/\n'
                                    '    Ultima\n'
                                    '    UltimaBuild\n'
                                    '    clang\n'
                                    '  lib/\n'
                                    '    ultima/\n'
                                    '      ultima-runtime.obj\n'
                                    '      src/runtime.c\n'
                                    '      include/ultima_base.h\n'
                                    '      include/cpu_features.h\n'
                                    '    clang/                 # Clang resource directory, with version '
                                    'subdirectory\n'
                                    '```\n'
                                    '\n'
                                    'The compiler and driver resolve the paths from the running executable, '
                                    'not\n'
                                    "from the shell's current directory or the path used to invoke the "
                                    'program.\n'
                                    'They do not fall back to paths on the build machine in portable mode. '
                                    'The\n'
                                    'existing `UltimaBuild --compiler` override remains available. Native '
                                    'object\n'
                                    'emission and checking do not require invoking Clang unless the '
                                    'selected\n'
                                    'compilation mode needs it. The runtime source is retained for\n'
                                    '`--runtime-source`; normal executable linking uses the runtime object.\n'
                                    '\n'
                                    'The portable build is staged by the UltimaToolchain CMake install '
                                    'component.\n'
                                    'The dependency bundler then adds LLVM shared libraries, Clang resources '
                                    'and\n'
                                    'LLD; the archive builder verifies extraction and runs native compiler '
                                    'smoke\n'
                                    'tests. See [compiler installation](compiler-installation.md) for the '
                                    'complete\n'
                                    'release workflow and system SDK requirements. The portable option alone '
                                    'does\n'
                                    'not create a complete archive or publish a release. The VS Code '
                                    'extension\n'
                                    'is independent of compiler releases.\n')),
 'docs/compiler-installation.md': ('created',
                                   (('54e14ff7e64f65a5f52a8327a9e0d2120e98cdffb820e5a8a3c18a0f39440aec',
                                     '8eb3cead578f884ab2c22e72b0823cad47356ac10afd5c01e10bde7b5449f5c9',
                                     'b783938fa54b59ffcae290d7d2532df9e5b52ba3a60535c30c9403ac24fb359c',
                                     '2d816a8768318963d5b07b17ec0034a2ffd05756a0ce80f1101ac5a415d72b20',
                                     '31bff44a56038a7f8e806c9f491b9c4d49c7cb9f401b631fbf0c827b020b760e'),
                                    '# Compiler installation\n'
                                    '\n'
                                    'The production compiler (`Ultima`) and build driver (`UltimaBuild`) can '
                                    'be\n'
                                    'built for an executable-relative installation. This is separate from '
                                    'the\n'
                                    'self-hosting compiler and the VS Code extension.\n'
                                    '\n'
                                    '## Install a prebuilt compiler\n'
                                    '\n'
                                    "Open the repository's [Releases "
                                    'page](https://github.com/nickbedner/ultima/releases)\n'
                                    'and select a compiler version tag (`v0.1.0`, for example, once '
                                    'published).\n'
                                    'Download the asset matching your OS and CPU architecture, plus '
                                    '`SHA256SUMS.txt`.\n'
                                    'The example filenames below use version 0.1.0; substitute the actual '
                                    'version.\n'
                                    '\n'
                                    '| Host | File |\n'
                                    '| --- | --- |\n'
                                    '| Windows x64 | `ultima-0.1.0-windows-x64.zip` |\n'
                                    '| Linux x64 | `ultima-0.1.0-linux-x64.tar.gz` |\n'
                                    '| macOS arm64 (Apple Silicon) | `ultima-0.1.0-macos-arm64.tar.gz` |\n'
                                    '\n'
                                    'Intel macOS and other architectures are not included in the initial '
                                    'matrix.\n'
                                    "Do not download GitHub's automatically generated source-code archives "
                                    'if you\n'
                                    'want the prebuilt compiler. The editor VSIX is a different download.\n'
                                    '\n'
                                    '### Native prerequisites\n'
                                    '\n'
                                    '- Windows: install Visual Studio Build Tools with the C++ workload, '
                                    'MSVC\n'
                                    '  x64 tools and a Windows SDK. Run the commands in Developer PowerShell '
                                    'for\n'
                                    '  VS or an x64 native tools command prompt with PowerShell launched '
                                    'from it.\n'
                                    '  A compatible Microsoft C/C++ runtime may also be needed to run the '
                                    'tools.\n'
                                    '- Linux: use a compatible x64 system with the C development headers, '
                                    'libc,\n'
                                    '  libstdc++, native linker and system shared libraries used by the '
                                    'release.\n'
                                    '  The initial CI baseline is Ubuntu 24.04; older distributions are not\n'
                                    '  guaranteed compatible. On Ubuntu, `sudo apt install build-essential`\n'
                                    '  supplies the usual native development tools; additional system '
                                    'libraries\n'
                                    '  may be required (see Dependency requirements below).\n'
                                    '- macOS: install the Xcode Command Line Tools (`xcode-select '
                                    '--install`) or\n'
                                    '  an appropriate Xcode SDK. The initial CI baseline is macOS 26 on '
                                    'ARM64.\n'
                                    '  Earlier OS versions are not yet validated. The archives are not '
                                    'notarized;\n'
                                    '  review the source and checksum before trusting the binaries, and '
                                    'follow\n'
                                    '  macOS security prompts rather than disabling system security.\n'
                                    '\n'
                                    'LLVM, Clang and LLD are bundled. You do not need a separate LLVM '
                                    'development\n'
                                    'installation to use a complete release. Keep the entire directory '
                                    'together;\n'
                                    'copying only the executable will break runtime and library discovery.\n'
                                    '\n'
                                    '### Windows (PowerShell)\n'
                                    '\n'
                                    'From the directory containing the downloaded archive:\n'
                                    '\n'
                                    '```powershell\n'
                                    'Get-FileHash -Algorithm SHA256 .\\ultima-0.1.0-windows-x64.zip\n'
                                    '```\n'
                                    '\n'
                                    'Compare the printed hash with the corresponding line of '
                                    '`SHA256SUMS.txt`.\n'
                                    'If it matches, extract to a new directory:\n'
                                    '\n'
                                    '```powershell\n'
                                    'Expand-Archive .\\ultima-0.1.0-windows-x64.zip -DestinationPath '
                                    '.\\ultima-install\n'
                                    '$install = (Resolve-Path .\\ultima-install\\ultima).Path\n'
                                    '$env:Path = "$install\\bin;$env:Path"\n'
                                    'New-Item -ItemType Directory .\\hello-project\n'
                                    'Set-Location .\\hello-project\n'
                                    'Copy-Item "$install\\share\\doc\\ultima\\hello.ult" .\\hello.ult\n'
                                    'Ultima --check hello.ult\n'
                                    'Ultima hello.ult -o hello.exe\n'
                                    'if ($LASTEXITCODE -eq 0) { .\\hello.exe }\n'
                                    '```\n'
                                    '\n'
                                    'The PATH change is for this PowerShell session only. For future '
                                    'sessions,\n'
                                    'add the extracted `bin` directory to your user PATH, or invoke the '
                                    'compiler\n'
                                    'by its full path. Keep using the configured native SDK environment to '
                                    'link.\n'
                                    '\n'
                                    '### Linux and macOS (shell)\n'
                                    '\n'
                                    'From the download directory, calculate the archive checksum. On Linux '
                                    'use\n'
                                    '`sha256sum ultima-0.1.0-linux-x64.tar.gz`; on macOS use\n'
                                    '`shasum -a 256 ultima-0.1.0-macos-arm64.tar.gz`. Compare it against '
                                    'the\n'
                                    'matching line of `SHA256SUMS.txt` before extracting.\n'
                                    '\n'
                                    '```sh\n'
                                    '# Linux: use this filename; on macOS substitute the macos-arm64 '
                                    'archive.\n'
                                    'mkdir ultima-install\n'
                                    'tar -xzf ultima-0.1.0-linux-x64.tar.gz -C ultima-install\n'
                                    'install_dir="$(cd ultima-install/ultima && pwd)"\n'
                                    'export PATH="$install_dir/bin:$PATH"\n'
                                    'mkdir hello-project\n'
                                    'cd hello-project\n'
                                    'cp "$install_dir/share/doc/ultima/hello.ult" hello.ult\n'
                                    'Ultima --check hello.ult && Ultima hello.ult -o hello && ./hello\n'
                                    '```\n'
                                    '\n'
                                    'The PATH change is for this shell session only. Add the same `bin` '
                                    'directory\n'
                                    'to your shell startup configuration if desired. No root installation is '
                                    'needed.\n'
                                    '\n'
                                    '### First program\n'
                                    '\n'
                                    'The shipped `hello.ult` contains:\n'
                                    '\n'
                                    '```ult\n'
                                    'i64 main() {\n'
                                    '  print("Hello, world!");\n'
                                    '  return 0;\n'
                                    '}\n'
                                    '```\n'
                                    '\n'
                                    'The final program output is `Hello, world!`. Compiler progress and '
                                    'link\n'
                                    'messages may also appear. Each release must compile and run this '
                                    'packaged\n'
                                    'example after archive extraction, along with the other smoke checks.\n'
                                    '\n'
                                    'Use `Ultima --check hello.ult` for checking only, or\n'
                                    '`Ultima -c hello.ult -o hello.obj` to emit a native object. For a '
                                    'multi-file\n'
                                    'program use `UltimaBuild -j 2 -o game main.ult other.ult` (choose '
                                    '`game.exe`\n'
                                    'on Windows). Copy the installed `lib/ultima/lib/` directory into your '
                                    'project\n'
                                    "as `lib/` to use the source library's relative includes, such as\n"
                                    '`include "lib/math.hult";`. See the language documentation for more '
                                    'examples.\n'
                                    '\n'
                                    '### Troubleshooting and upgrades\n'
                                    '\n'
                                    'If linking fails, verify the native SDK environment and system '
                                    'libraries.\n'
                                    'If the tools cannot find the runtime, check that `bin/` and `lib/` '
                                    'remain\n'
                                    'siblings under the extracted `ultima/` directory. Missing shared '
                                    'libraries\n'
                                    'usually mean a damaged or incomplete archive or an incompatible host.\n'
                                    'If the checksum differs, discard the download and obtain it again.\n'
                                    'To upgrade, extract a new release into a separate directory and update '
                                    'PATH.\n'
                                    'Keep the previous version until your projects build successfully with '
                                    'the new\n'
                                    'one. The compiler does not require the editor extension, an account, '
                                    'or\n'
                                    'network access during normal local compilation.\n'
                                    '\n'
                                    '## Build and stage\n'
                                    '\n'
                                    'Use a C23-capable Clang, CMake and an LLVM development installation '
                                    'exporting\n'
                                    '`LLVM-C`. Configure a separate portable build, for example:\n'
                                    '\n'
                                    '```sh\n'
                                    'cmake -S . -B build-portable -DCMAKE_C_COMPILER=clang '
                                    '-DLLVM_DIR=/path/to/llvm/lib/cmake/llvm -DCMAKE_BUILD_TYPE=Release '
                                    '-DBUILD_TESTING=OFF -DULTIMA_PORTABLE_TOOLCHAIN=ON\n'
                                    'cmake --build build-portable --config Release --target Ultima '
                                    'UltimaBuild\n'
                                    'cmake --install build-portable --config Release --prefix stage/ultima '
                                    '--component UltimaToolchain\n'
                                    '```\n'
                                    '\n'
                                    'On Windows use the absolute path to your Clang executable and LLVM '
                                    'CMake\n'
                                    'package. Build the targets before installing. Use an empty staging '
                                    'directory\n'
                                    'for each platform and configuration; installation is not a clean '
                                    'operation.\n'
                                    'Ordinary development builds leave `ULTIMA_PORTABLE_TOOLCHAIN` disabled '
                                    'and\n'
                                    'continue using build-tree paths. Portable binaries are intended to run '
                                    'from\n'
                                    'an installed layout, not directly from the build tree.\n'
                                    '\n'
                                    '## Layout\n'
                                    '\n'
                                    '```text\n'
                                    'ultima/\n'
                                    '  LICENSE\n'
                                    '  bin/\n'
                                    '    Ultima\n'
                                    '    UltimaBuild\n'
                                    '  lib/ultima/\n'
                                    '    ultima-runtime.obj\n'
                                    '    src/runtime.c\n'
                                    '    include/ultima_base.h\n'
                                    '    include/cpu_features.h\n'
                                    '    lib/                         # Ultima headers and native library '
                                    'sources\n'
                                    '  share/doc/ultima/compiler-installation.md\n'
                                    '  share/doc/ultima/hello.ult\n'
                                    '```\n'
                                    '\n'
                                    'Windows executables have the `.exe` extension. The runtime object is '
                                    'native\n'
                                    'to the platform that built it. The runtime source and headers also '
                                    'support\n'
                                    'explicit runtime-source compilation. Library headers still use the '
                                    "language's\n"
                                    'source-relative include rules: copy the `lib/ultima/lib` directory into '
                                    'a\n'
                                    'project as `lib/` to use existing `include "lib/math.hult";` examples '
                                    'without\n'
                                    'editing their paths. Native support sources such as `memory.c` and '
                                    '`thread.c`\n'
                                    'are provided for explicit linking; their existing platform restrictions '
                                    'apply.\n'
                                    '\n'
                                    '## Dependency requirements\n'
                                    '\n'
                                    'The CMake install step stages Ultima-owned files only. To assemble the '
                                    'native\n'
                                    'LLVM dependency bundle, use Python 3.11 or newer and CMake 3.21 or '
                                    'newer:\n'
                                    '\n'
                                    '```sh\n'
                                    'python tools/bundle_compiler_dependencies.py --build build-portable '
                                    '--config Release --stage stage/ultima --output stage/ultima-bundled '
                                    '--license /path/to/LLVM-LICENSE.txt\n'
                                    '```\n'
                                    '\n'
                                    'The bundler uses the exact LLVM shared library from the selected CMake '
                                    'build,\n'
                                    'Clang and the native LLD driver, and the complete Clang resource '
                                    'directory.\n'
                                    'Clang and LLD must have the same LLVM major version. Override the Clang '
                                    'path\n'
                                    'at configure time with `-DULTIMA_DISTRIBUTION_CLANG=/path/to/clang` if '
                                    'needed.\n'
                                    'On Linux the packaging host needs `readelf`, `objdump`, and `patchelf` '
                                    'when\n'
                                    'ELF search paths need changing. macOS packaging uses `otool`,\n'
                                    '`install_name_tool` and ad-hoc `codesign`; Windows uses the native '
                                    'CMake PE\n'
                                    'scanner with LLVM objdump (or dumpbin). Use a current CMake release.\n'
                                    '\n'
                                    'The bundle must be built on the target platform. Libraries outside the '
                                    'LLVM\n'
                                    'toolchain roots must be explicitly approved with `--extra-root`; '
                                    'repeat\n'
                                    '`--license` for the corresponding third-party redistribution notices. '
                                    'Do not\n'
                                    'copy proprietary system SDKs or toolchains into the archive. The '
                                    'bundler\n'
                                    'rejects missing or conflicting dependencies and checks that the staged\n'
                                    'binaries resolve bundled LLVM libraries rather than the build-host '
                                    'LLVM.\n'
                                    'The output directory must not exist. The original install stage '
                                    'remains\n'
                                    'unchanged if bundling fails.\n'
                                    '\n'
                                    'The finished dependency layout adds `bin/clang`, the platform LLD '
                                    'driver,\n'
                                    '`lib/clang/<version>/`, and shared libraries in `bin/` on Windows or '
                                    '`lib/`\n'
                                    'on Unix. LLVM license and dependency notices are under '
                                    '`share/licenses/llvm/`.\n'
                                    '\n'
                                    'End users do not need a separate LLVM installation for these packaged '
                                    'tools.\n'
                                    'Native system libraries and platform SDKs remain prerequisites: '
                                    'Windows\n'
                                    'requires the appropriate MSVC/Windows SDK development environment for\n'
                                    'linking, macOS needs the Xcode Command Line Tools or SDK, and Linux '
                                    'needs\n'
                                    'compatible libc, distro-provided shared libraries (such as zlib or '
                                    'libstdc++),\n'
                                    'system development libraries and a native linker for the\n'
                                    'default link mode. This is not a universal cross-compilation SDK. '
                                    'Verify all redistribution notices before publication.\n'
                                    '\n'
                                    '## Release archives\n'
                                    '\n'
                                    'After building, staging and bundling the native toolchain, run:\n'
                                    '\n'
                                    '```sh\n'
                                    'python tools/package_compiler.py --bundle stage/ultima-bundled '
                                    '--output-dir dist --version 0.1.0\n'
                                    '```\n'
                                    '\n'
                                    'The output is `ultima-0.1.0-<os>-<arch>.zip` on Windows or\n'
                                    '`ultima-0.1.0-<os>-<arch>.tar.gz` on Linux and macOS, containing one\n'
                                    '`ultima/` directory. The platform and architecture come from the '
                                    'native\n'
                                    'packaging Python process; run on the intended target architecture. The\n'
                                    'output directory must be outside the bundle and on a filesystem '
                                    'supporting\n'
                                    'hard links. Existing archives are never overwritten.\n'
                                    '\n'
                                    'The archive builder rejects symlinks, reparse points, case-colliding '
                                    'or\n'
                                    'nonportable paths, missing required components and empty licenses. It\n'
                                    'extracts its own archive to an unrelated temporary directory with '
                                    'spaces,\n'
                                    "checks each file's size and SHA-256 against the original inventory, "
                                    'and\n'
                                    'runs native smoke tests using that extracted installation. Publication\n'
                                    'requires Clang resource and LLD checks, a native C program, positive '
                                    'and\n'
                                    'negative Ultima source checks, object and depfile generation, '
                                    'runtime-object\n'
                                    'and runtime-source linking, the shipped hello-world example, a '
                                    'multi-unit UltimaBuild program, and a program\n'
                                    'using the packaged vector library. Each executable must return zero '
                                    'and\n'
                                    'print the expected value. The original bundle is not modified.\n'
                                    '\n'
                                    'The packaging host still needs its native SDK/system libraries; on '
                                    'Windows\n'
                                    'run in a configured developer environment. The smoke tests clear '
                                    'compiler\n'
                                    'and dynamic-loader environment overrides but retain native SDK settings '
                                    'and\n'
                                    'PATH for system tools. They are not a substitute for testing a release '
                                    'on a\n'
                                    'separate machine without LLVM installed. A smoke failure prevents '
                                    'creation\n'
                                    'of the final archive. GitHub publication and the release checksum list '
                                    'are\n'
                                    'separate steps.\n'
                                    '\n'
                                    'Run archive unit tests without LLVM development headers:\n'
                                    '\n'
                                    '```sh\n'
                                    'python -m unittest discover -s tests -p test_compiler_package.py\n'
                                    '```\n'
                                    '\n'
                                    '## Native compiler CI\n'
                                    '\n'
                                    'The **Ultima Compiler** GitHub Actions workflow builds the production '
                                    'tools\n'
                                    'and creates validated archives independently of the editor workflow. '
                                    'Run it\n'
                                    'from Actions using **Run workflow** and an archive version such as '
                                    '`0.1.0-dev`.\n'
                                    'The first native matrix covers Windows x64, Linux x64 and macOS arm64. '
                                    'It uses\n'
                                    'pinned LLVM 23.1.4 development archives (with SHA-256 verification) '
                                    'rather\n'
                                    'than toolchain-only installers or an unrelated runner LLVM. Intel macOS '
                                    'is\n'
                                    'not yet included in this matrix. Runner system libraries and SDKs are '
                                    'still\n'
                                    'required. On Unix the portable build accepts the shared `LLVM` CMake '
                                    'target\n'
                                    'when `LLVM-C` is not exported; a static-only package is rejected.\n'
                                    '\n'
                                    'The workflow runs packaging regression tests, configures a Release '
                                    'build,\n'
                                    'installs the toolchain component, bundles native dependencies, and runs '
                                    'the\n'
                                    'mandatory smoke suite on the extracted archive. Only a successful '
                                    'build\n'
                                    'uploads its platform archive under Actions artifacts. A failing '
                                    'platform\n'
                                    'retains its build log and cannot upload a passing artifact. Manual runs '
                                    'do not\n'
                                    'create GitHub Releases, modify tags or publish the extension. Tagged '
                                    'runs\n'
                                    'use the publication gate described below.\n'
                                    '\n'
                                    'The same pipeline can be run locally with Python 3.11+, Ninja, CMake '
                                    'and the\n'
                                    'native SDK environment (including a developer environment on Windows):\n'
                                    '\n'
                                    '```sh\n'
                                    'python tools/build_compiler_release.py --version 0.1.0-dev --work '
                                    '/path/to/new-work-directory --llvm-root /path/to/llvm\n'
                                    '```\n'
                                    '\n'
                                    'Omit `--llvm-root` to use the pinned archive on a supported native '
                                    'host; this\n'
                                    'requires `curl`, `tar` and space for the development SDK and staged '
                                    'packages.\n'
                                    'The work directory must not already exist. `--license` may be repeated '
                                    'for\n'
                                    'explicit redistribution notices when using an existing SDK; otherwise '
                                    'the\n'
                                    'pipeline collects notices from that SDK. Review third-party '
                                    'redistribution\n'
                                    'requirements before public release. The resulting tested archive is '
                                    'under\n'
                                    '`dist/` inside the work directory. A successful run is not proof of '
                                    'support\n'
                                    'on all OS versions or hardware configurations.\n'
                                    '\n'
                                    '## Publishing a compiler release\n'
                                    '\n'
                                    'After all three native builds have passed in a manual run, review the\n'
                                    'redistribution notices and commit the release changes. From the '
                                    'repository\n'
                                    'root, create and push a compiler version tag (not a `vscode-v` tag):\n'
                                    '\n'
                                    '```sh\n'
                                    'git tag -a v0.1.0 -m "Ultima 0.1.0"\n'
                                    'git push origin v0.1.0\n'
                                    '```\n'
                                    '\n'
                                    'The **Ultima Compiler** workflow runs the entire native build matrix '
                                    'again\n'
                                    'for that commit. Only after all three platforms pass does the release '
                                    'job\n'
                                    'receive repository write permission. It validates the exact three '
                                    'artifacts\n'
                                    'and their build-generated SHA-256 records, checks that the remote tag '
                                    'still\n'
                                    'identifies the built commit, and creates a draft release. The draft is\n'
                                    'published only after GitHub reports matching sizes and SHA-256 digests '
                                    'for\n'
                                    'every uploaded asset. The public release contains the three platform '
                                    'archives\n'
                                    'and `SHA256SUMS.txt`. Numeric versions are regular releases, while '
                                    'suffixed\n'
                                    'versions such as `v0.1.0-rc.1` are prereleases and are not marked '
                                    'latest.\n'
                                    'A failed publication may leave an unpublished draft; inspect it and '
                                    'resolve\n'
                                    'the failure before retrying. The workflow never automatically '
                                    'overwrites or\n'
                                    'deletes existing release assets. Manual workflow runs remain '
                                    'artifact-only.\n'
                                    'The editor and Marketplace workflows are independent.\n'
                                    '\n'
                                    "Users can download the compiler from the repository's Releases page. "
                                    'On\n'
                                    'Linux use `sha256sum -c SHA256SUMS.txt` after downloading all archives; '
                                    'on\n'
                                    'macOS use `shasum -a 256 -c SHA256SUMS.txt`. For a single download '
                                    'compare\n'
                                    'its calculated digest against its line in the checksum file. In '
                                    'PowerShell\n'
                                    'use `Get-FileHash -Algorithm SHA256 <archive>`. These checks detect '
                                    'corrupt\n'
                                    'transfers; they are not an independent code-signing mechanism. Native '
                                    'system\n'
                                    'SDK requirements still apply.\n')),
 'examples/release_hello.ult': ('created', ((), 'i64 main() {\n  print("Hello, world!");\n  return 0;\n}\n')),
 'include/compiler_toolchain.h': ('created',
                                  (('47e03c6a699a827ab72f5ab3721a0b6644ff789171d249c8503c43fa8dab3926',),
                                   '#pragma once\n'
                                   '#include "compiler_arena.h"\n'
                                   '#include <stdio.h>\n'
                                   '#include <string.h>\n'
                                   '\n'
                                   '// Build-tree paths remain the default. Distribution builds deliberately '
                                   'use\n'
                                   '// only the installed layout, never the build machine or the working '
                                   'directory.\n'
                                   'struct CompilerToolchain {\n'
                                   '  const char* compiler;\n'
                                   '  const char* clang;\n'
                                   '  const char* runtime_source;\n'
                                   '  const char* runtime_object;\n'
                                   '};\n'
                                   '\n'
                                   '#ifdef ULTIMA_PORTABLE_TOOLCHAIN\n'
                                   '#ifdef _WIN32\n'
                                   '#include <windows.h>\n'
                                   '#elif defined(__APPLE__)\n'
                                   '#include <mach-o/dyld.h>\n'
                                   '#include <stdlib.h>\n'
                                   '#else\n'
                                   '#include <unistd.h>\n'
                                   '#endif\n'
                                   '\n'
                                   'static inline char* compiler_toolchain_join(struct CompilerArena* '
                                   'arena,\n'
                                   '                                            const char* directory, const '
                                   'char* suffix) {\n'
                                   '  size_t n=strlen(directory), m=strlen(suffix);\n'
                                   '  if (n > SIZE_MAX-m-2) return NULL;\n'
                                   '  char* path=compiler_arena_alloc(arena,n+m+2,FALSE);\n'
                                   '  if (!path) return NULL;\n'
                                   "  memcpy(path,directory,n); path[n]='/'; memcpy(path+n+1,suffix,m+1);\n"
                                   '  return path;\n'
                                   '}\n'
                                   '\n'
                                   'static inline b8 compiler_toolchain_resolve(struct CompilerArena* '
                                   'arena,\n'
                                   '                                            struct CompilerToolchain* '
                                   'paths) {\n'
                                   '  // Bounded OS paths; no argv[0] or PATH lookup, including in worker '
                                   'requests.\n'
                                   '  char executable[32768];\n'
                                   '#ifdef _WIN32\n'
                                   '  DWORD count=GetModuleFileNameA(NULL,executable,(DWORD)sizeof '
                                   'executable);\n'
                                   '  if (!count || count >= sizeof executable) goto failed;\n'
                                   '#elif defined(__APPLE__)\n'
                                   '  char raw[sizeof executable];\n'
                                   '  uint32_t capacity=(uint32_t)sizeof raw;\n'
                                   '  if (_NSGetExecutablePath(raw,&capacity) != 0 || '
                                   '!realpath(raw,executable)) goto failed;\n'
                                   '#elif defined(__linux__)\n'
                                   '  ssize_t count=readlink("/proc/self/exe",executable,sizeof '
                                   'executable-1);\n'
                                   '  if (count <= 0 || (size_t)count >= sizeof executable-1) goto failed;\n'
                                   "  executable[count]='\\0';\n"
                                   '#else\n'
                                   '  goto failed;\n'
                                   '#endif\n'
                                   "  char* slash=strrchr(executable,'/');\n"
                                   '#ifdef _WIN32\n'
                                   "  char* backslash=strrchr(executable,'\\\\');\n"
                                   '  if (backslash && (!slash || backslash > slash)) slash=backslash;\n'
                                   '#endif\n'
                                   '  if (!slash) goto failed;\n'
                                   "  *slash='\\0';\n"
                                   '#ifdef _WIN32\n'
                                   '  '
                                   'paths->compiler=compiler_toolchain_join(arena,executable,"Ultima.exe");\n'
                                   '  paths->clang=compiler_toolchain_join(arena,executable,"clang.exe");\n'
                                   '#else\n'
                                   '  paths->compiler=compiler_toolchain_join(arena,executable,"Ultima");\n'
                                   '  paths->clang=compiler_toolchain_join(arena,executable,"clang");\n'
                                   '#endif\n'
                                   '  '
                                   'paths->runtime_source=compiler_toolchain_join(arena,executable,"../lib/ultima/src/runtime.c");\n'
                                   '  '
                                   'paths->runtime_object=compiler_toolchain_join(arena,executable,"../lib/ultima/ultima-runtime.obj");\n'
                                   '  if (paths->compiler && paths->clang && paths->runtime_source && '
                                   'paths->runtime_object) return TRUE;\n'
                                   'failed:\n'
                                   '  fputs("Cannot resolve the installed Ultima toolchain relative to its '
                                   'executable\\n",stderr);\n'
                                   '  return FALSE;\n'
                                   '}\n'
                                   '#else\n'
                                   'static inline b8 compiler_toolchain_resolve(struct CompilerArena* '
                                   'arena,\n'
                                   '                                            struct CompilerToolchain* '
                                   'paths) {\n'
                                   '  (void)arena; (void)paths;\n'
                                   '  return TRUE;\n'
                                   '}\n'
                                   '#endif\n')),
 'src/driver/compiler_driver.c': ('contexts',
                                  [['#include "compiler_source.h"\n'
                                    '#include "compiler_object_cache.h"\n'
                                    '#include "compiler_pdb.h"\n'
                                    '#include "compiler_link.h"\n'
                                    '\n'
                                    '#ifndef ULTIMA_CLANG_PATH\n'
                                    '#define ULTIMA_CLANG_PATH "C:\\\\LLVM-dev\\\\bin\\\\clang.exe"\n'
                                    '#endif\n',
                                    '#include "compiler_source.h"\n'
                                    '#include "compiler_object_cache.h"\n'
                                    '#include "compiler_pdb.h"\n'
                                    '#include "compiler_link.h"\n'
                                    '#include "compiler_toolchain.h"\n'
                                    '\n'
                                    '#ifndef ULTIMA_CLANG_PATH\n'
                                    '#define ULTIMA_CLANG_PATH "C:\\\\LLVM-dev\\\\bin\\\\clang.exe"\n'
                                    '#endif\n'],
                                   ['    if (errno!=ERANGE) return NULL;\n'
                                    '  }\n'
                                    '  return NULL;\n'
                                    '}\n'
                                    'internal b8 prepare_object_cache(struct ObjectCache* cache, const '
                                    'struct TargetOptions* options) {\n'
                                    '  if (!cache->valid) return FALSE;\n'
                                    '  struct CompilerArenaMark mark=compiler_arena_mark(cache->arena);\n'
                                    '  char* cwd=object_cache_cwd(cache->arena);\n'
                                    '  b8 ok = native_cache_prepare(cache, options, cwd, '
                                    'ULTIMA_CLANG_PATH);\n'
                                    '  if(!ok) { cache->valid=FALSE; '
                                    'compiler_arena_rewind(cache->arena,mark); }\n'
                                    '  return ok;\n'
                                    '}\n'
                                    'internal int compile_main(int argc, char** argv, struct CompilerArena* '
                                    'driver, struct CompilerArena* backend) {\n'
                                    '  b8 check_only = FALSE;\n'
                                    '  b8 object_only = FALSE;\n'
                                    '  b8 runtime_source = FALSE;\n'
                                    '  const char* source_path = NULL;\n',
                                    '    if (errno!=ERANGE) return NULL;\n'
                                    '  }\n'
                                    '  return NULL;\n'
                                    '}\n'
                                    'internal b8 prepare_object_cache(struct ObjectCache* cache, const '
                                    'struct TargetOptions* options,\n'
                                    '                                 const char* clang_path) {\n'
                                    '  if (!cache->valid) return FALSE;\n'
                                    '  struct CompilerArenaMark mark=compiler_arena_mark(cache->arena);\n'
                                    '  char* cwd=object_cache_cwd(cache->arena);\n'
                                    '  b8 ok = native_cache_prepare(cache, options, cwd, clang_path);\n'
                                    '  if(!ok) { cache->valid=FALSE; '
                                    'compiler_arena_rewind(cache->arena,mark); }\n'
                                    '  return ok;\n'
                                    '}\n'
                                    'internal int compile_main(int argc, char** argv, struct CompilerArena* '
                                    'driver, struct CompilerArena* backend) {\n'
                                    '#ifdef ULTIMA_PORTABLE_TOOLCHAIN\n'
                                    '  struct CompilerToolchain toolchain = {0};\n'
                                    '#else\n'
                                    '  struct CompilerToolchain toolchain = {NULL, ULTIMA_CLANG_PATH, '
                                    'ULTIMA_RUNTIME_PATH, ULTIMA_RUNTIME_OBJECT_PATH};\n'
                                    '#endif\n'
                                    '  if (!compiler_toolchain_resolve(driver,&toolchain)) return 1;\n'
                                    '  b8 check_only = FALSE;\n'
                                    '  b8 object_only = FALSE;\n'
                                    '  b8 runtime_source = FALSE;\n'
                                    '  const char* source_path = NULL;\n'],
                                   ['    pdb=compiler_pdb_path(driver,out_exe);\n'
                                    '    '
                                    'if(!pdb||!compiler_pdb_safe(pdb,TRUE)||!compiler_pdb_executable_safe(out_exe,TRUE)||\n'
                                    '       '
                                    'dependency_same_file(pdb,out_exe)||dependency_same_file(pdb,input_file)||\n'
                                    '       '
                                    'dependency_same_file(out_exe,input_file)||dependency_same_file(pdb,argv[0])||\n'
                                    '       '
                                    'dependency_same_file(out_exe,argv[0])||dependency_same_file(pdb,ULTIMA_CLANG_PATH)||\n'
                                    '       dependency_same_file(out_exe,ULTIMA_CLANG_PATH)) {\n'
                                    '      fprintf(stderr,"Unsafe debug executable or PDB output: '
                                    '%s\\n",out_exe);return 1;\n'
                                    '    }\n'
                                    '    for(int '
                                    'i=0;i<link_count;i++)if(dependency_same_file(pdb,link_inputs[i])||dependency_same_file(out_exe,link_inputs[i])) '
                                    '{\n'
                                    '      fprintf(stderr,"Debug output aliases link input: '
                                    '%s\\n",link_inputs[i]);return 1;\n',
                                    '    pdb=compiler_pdb_path(driver,out_exe);\n'
                                    '    '
                                    'if(!pdb||!compiler_pdb_safe(pdb,TRUE)||!compiler_pdb_executable_safe(out_exe,TRUE)||\n'
                                    '       '
                                    'dependency_same_file(pdb,out_exe)||dependency_same_file(pdb,input_file)||\n'
                                    '       '
                                    'dependency_same_file(out_exe,input_file)||dependency_same_file(pdb,argv[0])||\n'
                                    '       '
                                    'dependency_same_file(out_exe,argv[0])||dependency_same_file(pdb,toolchain.clang)||\n'
                                    '       dependency_same_file(out_exe,toolchain.clang)) {\n'
                                    '      fprintf(stderr,"Unsafe debug executable or PDB output: '
                                    '%s\\n",out_exe);return 1;\n'
                                    '    }\n'
                                    '    for(int '
                                    'i=0;i<link_count;i++)if(dependency_same_file(pdb,link_inputs[i])||dependency_same_file(out_exe,link_inputs[i])) '
                                    '{\n'
                                    '      fprintf(stderr,"Debug output aliases link input: '
                                    '%s\\n",link_inputs[i]);return 1;\n'],
                                   ['  }\n'
                                    '#endif\n'
                                    '  // Protect the shared build artifact (and its source) from accidental '
                                    'output\n'
                                    '  // aliases, including existing hard links and symbolic links.\n'
                                    '  const char* runtime_object = ULTIMA_RUNTIME_OBJECT_PATH;\n'
                                    '  const char* runtime_path = (!runtime_source && *runtime_object) ? '
                                    'runtime_object : ULTIMA_RUNTIME_PATH;\n'
                                    '  if (!check_only) {\n'
                                    '    const char* outputs[] = {out_exe, depfile, (object_only || pdb) ? '
                                    'NULL : "main.obj", pdb};\n'
                                    '    for (size_t i = 0; i < sizeof(outputs)/sizeof(outputs[0]); i++) {\n'
                                    '      if (target_options.pgo && outputs[i] &&\n'
                                    '          ((target_options.profile && '
                                    'dependency_same_file(outputs[i],target_options.profile)) ||\n'
                                    '           dependency_same_file(outputs[i],input_file) || '
                                    'dependency_same_file(outputs[i],argv[0]) ||\n'
                                    '           dependency_same_file(outputs[i],ULTIMA_CLANG_PATH))) {\n'
                                    '        fprintf(stderr,"PGO output aliases a protected input: '
                                    '%s\\n",outputs[i]);return 1;\n'
                                    '      }\n'
                                    '      if(target_options.pgo && outputs[i]) {\n'
                                    '        for(int '
                                    'j=0;j<link_count;j++)if(dependency_same_file(outputs[i],link_inputs[j])) '
                                    '{\n'
                                    '          fprintf(stderr,"PGO output aliases link input: '
                                    '%s\\n",outputs[i]);return 1;\n'
                                    '        }\n'
                                    '      }\n'
                                    '      if (outputs[i] && ((*runtime_object && '
                                    'dependency_same_file(outputs[i], runtime_object)) ||\n'
                                    '                         dependency_same_file(outputs[i], '
                                    'ULTIMA_RUNTIME_PATH))) {\n'
                                    '        fprintf(stderr, "Output must not overwrite the shared runtime: '
                                    '%s\\n", outputs[i]);\n'
                                    '        return 1;\n'
                                    '      }\n'
                                    '    }\n',
                                    '  }\n'
                                    '#endif\n'
                                    '  // Protect the shared build artifact (and its source) from accidental '
                                    'output\n'
                                    '  // aliases, including existing hard links and symbolic links.\n'
                                    '  const char* runtime_object = toolchain.runtime_object;\n'
                                    '  const char* runtime_path = (!runtime_source && *runtime_object) ? '
                                    'runtime_object : toolchain.runtime_source;\n'
                                    '  if (!check_only) {\n'
                                    '    const char* outputs[] = {out_exe, depfile, (object_only || pdb) ? '
                                    'NULL : "main.obj", pdb};\n'
                                    '    for (size_t i = 0; i < sizeof(outputs)/sizeof(outputs[0]); i++) {\n'
                                    '      if (target_options.pgo && outputs[i] &&\n'
                                    '          ((target_options.profile && '
                                    'dependency_same_file(outputs[i],target_options.profile)) ||\n'
                                    '           dependency_same_file(outputs[i],input_file) || '
                                    'dependency_same_file(outputs[i],argv[0]) ||\n'
                                    '           dependency_same_file(outputs[i],toolchain.clang))) {\n'
                                    '        fprintf(stderr,"PGO output aliases a protected input: '
                                    '%s\\n",outputs[i]);return 1;\n'
                                    '      }\n'
                                    '      if(target_options.pgo && outputs[i]) {\n'
                                    '        for(int '
                                    'j=0;j<link_count;j++)if(dependency_same_file(outputs[i],link_inputs[j])) '
                                    '{\n'
                                    '          fprintf(stderr,"PGO output aliases link input: '
                                    '%s\\n",outputs[i]);return 1;\n'
                                    '        }\n'
                                    '      }\n'
                                    '      if (outputs[i] && ((*runtime_object && '
                                    'dependency_same_file(outputs[i], runtime_object)) ||\n'
                                    '                         dependency_same_file(outputs[i], '
                                    'toolchain.runtime_source))) {\n'
                                    '        fprintf(stderr, "Output must not overwrite the shared runtime: '
                                    '%s\\n", outputs[i]);\n'
                                    '        return 1;\n'
                                    '      }\n'
                                    '    }\n'],
                                   ['\n'
                                    '  if (object_cache_directory) {\n'
                                    '    double lookup_started=profile_begin();\n'
                                    '    compile_profile.object_cache_status="bypass";\n'
                                    '    if (prepare_object_cache(&object_cache,&target_options)) {\n'
                                    '      compile_profile.object_cache_status="miss";\n'
                                    '      // Refuse existing aliases of the cache bundle, including hard '
                                    'links.\n'
                                    '      if ((target_options.profile && '
                                    'dependency_same_file(target_options.profile,object_cache.entry)) ||\n'
                                    '          dependency_same_file(out_exe,object_cache.entry) ||\n',
                                    '\n'
                                    '  if (object_cache_directory) {\n'
                                    '    double lookup_started=profile_begin();\n'
                                    '    compile_profile.object_cache_status="bypass";\n'
                                    '    if '
                                    '(prepare_object_cache(&object_cache,&target_options,toolchain.clang)) '
                                    '{\n'
                                    '      compile_profile.object_cache_status="miss";\n'
                                    '      // Refuse existing aliases of the cache bundle, including hard '
                                    'links.\n'
                                    '      if ((target_options.profile && '
                                    'dependency_same_file(target_options.profile,object_cache.entry)) ||\n'
                                    '          dependency_same_file(out_exe,object_cache.entry) ||\n'],
                                   ['      '
                                    'native_dispose(&native);compiler_arena_dispose(&semantic_storage);parser_dispose(&parser);return '
                                    '1;\n'
                                    '    }\n'
                                    '  }\n'
                                    '  started = profile_begin();\n'
                                    '  if (!native_emit(&native, driver, ULTIMA_CLANG_PATH, obj_path)) {\n'
                                    '    if (debug_stage && (target_options.pgo || !target_options.lto)) {\n'
                                    '      remove(obj_path); compiler_pdb_cleanup(debug_stage,NULL,NULL);\n'
                                    '    }\n'
                                    '    native_dispose(&native);\n',
                                    '      '
                                    'native_dispose(&native);compiler_arena_dispose(&semantic_storage);parser_dispose(&parser);return '
                                    '1;\n'
                                    '    }\n'
                                    '  }\n'
                                    '  started = profile_begin();\n'
                                    '  if (!native_emit(&native, driver, toolchain.clang, obj_path)) {\n'
                                    '    if (debug_stage && (target_options.pgo || !target_options.lto)) {\n'
                                    '      remove(obj_path); compiler_pdb_cleanup(debug_stage,NULL,NULL);\n'
                                    '    }\n'
                                    '    native_dispose(&native);\n'],
                                   ['  }\n'
                                    '\n'
                                    '  // Link step to turn obj in exe\n'
                                    '  started = profile_begin();\n'
                                    '  link_executable(ULTIMA_CLANG_PATH, obj_path, runtime_path, out_exe,\n'
                                    '                  link_inputs, link_count, driver, '
                                    'target_options.debug, pdb, debug_stage,\n'
                                    '                  target_options.pgo, target_options.pgo && '
                                    '!target_options.profile);\n'
                                    '  profile_end(PROF_LINK, started);\n'
                                    '  printf("Built: %s\\n", out_exe);\n',
                                    '  }\n'
                                    '\n'
                                    '  // Link step to turn obj in exe\n'
                                    '  started = profile_begin();\n'
                                    '  link_executable(toolchain.clang, obj_path, runtime_path, out_exe,\n'
                                    '                  link_inputs, link_count, driver, '
                                    'target_options.debug, pdb, debug_stage,\n'
                                    '                  target_options.pgo, target_options.pgo && '
                                    '!target_options.profile);\n'
                                    '  profile_end(PROF_LINK, started);\n'
                                    '  printf("Built: %s\\n", out_exe);\n']]),
 'src/driver/driver_build.c': ('contexts',
                               [['#include "compiler_windows_args.h"\n'
                                 '#include "compiler_file_identity.h"\n'
                                 '#include "compiler_object_cache.h"\n'
                                 '#include "compiler_pdb.h"\n'
                                 '#include "compiler_worker_live.h"\n'
                                 '#include "compiler_worker_ipc.h"\n'
                                 '#include <stdio.h>\n'
                                 '#include <stdlib.h>\n',
                                 '#include "compiler_windows_args.h"\n'
                                 '#include "compiler_file_identity.h"\n'
                                 '#include "compiler_object_cache.h"\n'
                                 '#include "compiler_pdb.h"\n'
                                 '#include "compiler_toolchain.h"\n'
                                 '#include "compiler_worker_live.h"\n'
                                 '#include "compiler_worker_ipc.h"\n'
                                 '#include <stdio.h>\n'
                                 '#include <stdlib.h>\n'],
                                ['  fputs("       UltimaBuild --daemon-session (binary request stream on '
                                 'stdin)\\n",stderr);\n'
                                 '  return 2;\n'
                                 '}\n'
                                 'static int build(int argc,char** argv,struct CompilerArena* arena,struct '
                                 'DaemonPool* pool) {\n'
                                 '  const char* compiler=ULTIMA_COMPILER_PATH; const char* output=NULL;\n'
                                 '  const char* runtime=ULTIMA_RUNTIME_OBJECT_PATH;\n'
                                 '  const char* link_cache_dir=NULL;const char* link_stamp=NULL; b8 '
                                 'named_library=FALSE,link_dependencies=FALSE;\n'
                                 '  b8 pgo=FALSE;const char* profile=NULL;u8 profile_digest[32];\n'
                                 '  b8 lto=FALSE,thin_lto=FALSE,debug=FALSE;const char* opt_arg=NULL;const '
                                 'char* thin_cache=NULL;\n'
                                 '  unsigned workers=default_jobs(); b8 '
                                 'jobs_set=FALSE,compiler_set=FALSE,runtime_set=FALSE,persistent_workers=FALSE;\n',
                                 '  fputs("       UltimaBuild --daemon-session (binary request stream on '
                                 'stdin)\\n",stderr);\n'
                                 '  return 2;\n'
                                 '}\n'
                                 'static int build(int argc,char** argv,struct CompilerArena* arena,struct '
                                 'DaemonPool* pool) {\n'
                                 '#ifdef ULTIMA_PORTABLE_TOOLCHAIN\n'
                                 '  struct CompilerToolchain toolchain = {0};\n'
                                 '#else\n'
                                 '  struct CompilerToolchain toolchain = {ULTIMA_COMPILER_PATH, '
                                 'ULTIMA_CLANG_PATH, ULTIMA_RUNTIME_PATH, ULTIMA_RUNTIME_OBJECT_PATH};\n'
                                 '#endif\n'
                                 '  if (!compiler_toolchain_resolve(arena,&toolchain)) return 1;\n'
                                 '  const char* compiler=toolchain.compiler; const char* output=NULL;\n'
                                 '  const char* runtime=toolchain.runtime_object;\n'
                                 '  const char* link_cache_dir=NULL;const char* link_stamp=NULL; b8 '
                                 'named_library=FALSE,link_dependencies=FALSE;\n'
                                 '  b8 pgo=FALSE;const char* profile=NULL;u8 profile_digest[32];\n'
                                 '  b8 lto=FALSE,thin_lto=FALSE,debug=FALSE;const char* opt_arg=NULL;const '
                                 'char* thin_cache=NULL;\n'
                                 '  unsigned workers=default_jobs(); b8 '
                                 'jobs_set=FALSE,compiler_set=FALSE,runtime_set=FALSE,persistent_workers=FALSE;\n'],
                                ['      '
                                 'pgo=TRUE;flags[flag_count++]=a;profile=argv[++i];flags[flag_count++]=profile;\n'
                                 '      protected_paths[protected_count++]=profile;\n'
                                 '    }\n'
                                 '    else '
                                 'if(!strcmp(a,"--thinlto-cache")&&!thin_cache&&i+1<argc&&path_argument(argv[i+1])) '
                                 'thin_cache=argv[++i];\n'
                                 '    else if(!strcmp(a,"--runtime-source")&&!runtime_set) '
                                 '{runtime_set=TRUE;runtime=ULTIMA_RUNTIME_PATH;}\n'
                                 '    else if(!strcmp(a,"--link")&&i+1<argc&&path_argument(argv[i+1])) '
                                 '{links[link_count++]=argv[++i];protected_paths[protected_count++]=argv[i];}\n'
                                 '    else '
                                 'if(!strcmp(a,"--link-cache")&&!link_cache_dir&&i+1<argc&&path_argument(argv[i+1])) '
                                 'link_cache_dir=argv[++i];\n'
                                 '    else if(!strcmp(a,"--link-cache-dependencies")&&!link_dependencies) '
                                 'link_dependencies=TRUE;\n'
                                 '    else '
                                 'if(!strcmp(a,"--link-cache-stamp")&&!link_stamp&&i+1<argc&&path_argument(argv[i+1])) '
                                 'link_stamp=argv[++i];\n',
                                 '      '
                                 'pgo=TRUE;flags[flag_count++]=a;profile=argv[++i];flags[flag_count++]=profile;\n'
                                 '      protected_paths[protected_count++]=profile;\n'
                                 '    }\n'
                                 '    else '
                                 'if(!strcmp(a,"--thinlto-cache")&&!thin_cache&&i+1<argc&&path_argument(argv[i+1])) '
                                 'thin_cache=argv[++i];\n'
                                 '    else if(!strcmp(a,"--runtime-source")&&!runtime_set) '
                                 '{runtime_set=TRUE;runtime=toolchain.runtime_source;}\n'
                                 '    else if(!strcmp(a,"--link")&&i+1<argc&&path_argument(argv[i+1])) '
                                 '{links[link_count++]=argv[++i];protected_paths[protected_count++]=argv[i];}\n'
                                 '    else '
                                 'if(!strcmp(a,"--link-cache")&&!link_cache_dir&&i+1<argc&&path_argument(argv[i+1])) '
                                 'link_cache_dir=argv[++i];\n'
                                 '    else if(!strcmp(a,"--link-cache-dependencies")&&!link_dependencies) '
                                 'link_dependencies=TRUE;\n'
                                 '    else '
                                 'if(!strcmp(a,"--link-cache-stamp")&&!link_stamp&&i+1<argc&&path_argument(argv[i+1])) '
                                 'link_stamp=argv[++i];\n'],
                                ['    if(strcmp(opt_arg,"-O2")&&strcmp(opt_arg,"-O3")) {\n'
                                 '      fprintf(stderr,"--lto requires -O2 or -O3\\n");return 2;\n'
                                 '    }\n'
                                 '  }\n'
                                 '  if(!*runtime) runtime=ULTIMA_RUNTIME_PATH;\n'
                                 '  const char* pdb=NULL;\n'
                                 '#ifdef _WIN32\n'
                                 '  if(debug) {\n'
                                 '    pdb=compiler_pdb_path(arena,output);\n'
                                 '    '
                                 'if(!pdb||!compiler_pdb_safe(pdb,TRUE)||compiler_same_file(output,pdb)||compiler_same_file(pdb,argv[0])||\n'
                                 '       '
                                 'compiler_same_file(pdb,compiler)||compiler_same_file(pdb,ULTIMA_CLANG_PATH)||compiler_same_file(pdb,ULTIMA_RUNTIME_PATH)||\n'
                                 '       '
                                 'compiler_same_file(pdb,runtime)||(*ULTIMA_RUNTIME_OBJECT_PATH&&compiler_same_file(pdb,ULTIMA_RUNTIME_OBJECT_PATH))||\n'
                                 '       (link_stamp&&compiler_same_file(pdb,link_stamp))) {\n'
                                 '      fprintf(stderr,"Unsafe PDB output: %s\\n",pdb?pdb:output);return 1;\n'
                                 '    }\n'
                                 '    for(size_t '
                                 'i=0;i<unit_count;i++)if(compiler_same_file(pdb,units[i].source)) '
                                 '{fprintf(stderr,"PDB aliases source: %s\\n",pdb);return 1;}\n'
                                 '    for(size_t '
                                 'i=0;i<protected_count;i++)if(compiler_same_file(pdb,protected_paths[i])) '
                                 '{fprintf(stderr,"PDB aliases link input: %s\\n",pdb);return 1;}\n'
                                 '  }\n'
                                 '#endif\n'
                                 '  '
                                 'if(!output_safe(output)||compiler_same_file(output,argv[0])||compiler_same_file(output,compiler)||compiler_same_file(output,ULTIMA_CLANG_PATH)||compiler_same_file(output,ULTIMA_RUNTIME_PATH)||compiler_same_file(output,runtime)||(*ULTIMA_RUNTIME_OBJECT_PATH&&compiler_same_file(output,ULTIMA_RUNTIME_OBJECT_PATH))) '
                                 '{\n'
                                 '    fprintf(stderr,"Unsafe executable output: %s\\n",output);return 1;\n'
                                 '  }\n'
                                 '  if(link_stamp&&compiler_same_file(output,link_stamp)) '
                                 '{fprintf(stderr,"Output aliases link cache stamp: %s\\n",output);return '
                                 '1;}\n'
                                 '  for(size_t i=0;i<unit_count;i++) '
                                 'if(compiler_same_file(output,units[i].source)) {fprintf(stderr,"Output '
                                 'aliases source: %s\\n",output);return 1;}\n',
                                 '    if(strcmp(opt_arg,"-O2")&&strcmp(opt_arg,"-O3")) {\n'
                                 '      fprintf(stderr,"--lto requires -O2 or -O3\\n");return 2;\n'
                                 '    }\n'
                                 '  }\n'
                                 '  if(!*runtime) runtime=toolchain.runtime_source;\n'
                                 '  const char* pdb=NULL;\n'
                                 '#ifdef _WIN32\n'
                                 '  if(debug) {\n'
                                 '    pdb=compiler_pdb_path(arena,output);\n'
                                 '    '
                                 'if(!pdb||!compiler_pdb_safe(pdb,TRUE)||compiler_same_file(output,pdb)||compiler_same_file(pdb,argv[0])||\n'
                                 '       '
                                 'compiler_same_file(pdb,compiler)||compiler_same_file(pdb,toolchain.clang)||compiler_same_file(pdb,toolchain.runtime_source)||\n'
                                 '       '
                                 'compiler_same_file(pdb,runtime)||(*toolchain.runtime_object&&compiler_same_file(pdb,toolchain.runtime_object))||\n'
                                 '       (link_stamp&&compiler_same_file(pdb,link_stamp))) {\n'
                                 '      fprintf(stderr,"Unsafe PDB output: %s\\n",pdb?pdb:output);return 1;\n'
                                 '    }\n'
                                 '    for(size_t '
                                 'i=0;i<unit_count;i++)if(compiler_same_file(pdb,units[i].source)) '
                                 '{fprintf(stderr,"PDB aliases source: %s\\n",pdb);return 1;}\n'
                                 '    for(size_t '
                                 'i=0;i<protected_count;i++)if(compiler_same_file(pdb,protected_paths[i])) '
                                 '{fprintf(stderr,"PDB aliases link input: %s\\n",pdb);return 1;}\n'
                                 '  }\n'
                                 '#endif\n'
                                 '  '
                                 'if(!output_safe(output)||compiler_same_file(output,argv[0])||compiler_same_file(output,compiler)||compiler_same_file(output,toolchain.clang)||compiler_same_file(output,toolchain.runtime_source)||compiler_same_file(output,runtime)||(*toolchain.runtime_object&&compiler_same_file(output,toolchain.runtime_object))) '
                                 '{\n'
                                 '    fprintf(stderr,"Unsafe executable output: %s\\n",output);return 1;\n'
                                 '  }\n'
                                 '  if(link_stamp&&compiler_same_file(output,link_stamp)) '
                                 '{fprintf(stderr,"Output aliases link cache stamp: %s\\n",output);return '
                                 '1;}\n'
                                 '  for(size_t i=0;i<unit_count;i++) '
                                 'if(compiler_same_file(output,units[i].source)) {fprintf(stderr,"Output '
                                 'aliases source: %s\\n",output);return 1;}\n'],
                                ['    size_t count=0;\n'
                                 '    const char** '
                                 'link=allocate(arena,unit_count+link_count+34,sizeof(*link));\n'
                                 '    if(!link) failed=TRUE;\n'
                                 '    else {\n'
                                 '      link[count++]=ULTIMA_CLANG_PATH;\n'
                                 '      if(pgo)link[count++]="--no-default-config";\n'
                                 '      if(pgo&&!profile)link[count++]="-fprofile-generate";\n'
                                 '      for(size_t i=0;i<unit_count;i++)link[count++]=units[i].object;\n'
                                 '      link[count++]=runtime;\n',
                                 '    size_t count=0;\n'
                                 '    const char** '
                                 'link=allocate(arena,unit_count+link_count+34,sizeof(*link));\n'
                                 '    if(!link) failed=TRUE;\n'
                                 '    else {\n'
                                 '      link[count++]=toolchain.clang;\n'
                                 '      if(pgo)link[count++]="--no-default-config";\n'
                                 '      if(pgo&&!profile)link[count++]="-fprofile-generate";\n'
                                 '      for(size_t i=0;i<unit_count;i++)link[count++]=units[i].object;\n'
                                 '      link[count++]=runtime;\n'],
                                ['      struct LinkCacheRequest '
                                 'request={.directory=link_cache_dir,.stamp=link_stamp,.dependency_file=depfile,.output=output,.pdb=pdb,\n'
                                 '#ifdef _WIN32\n'
                                 '        .coff_dependencies=depfile!=NULL,\n'
                                 '#endif\n'
                                 '        '
                                 '.driver=ULTIMA_CLANG_PATH,.runtime=runtime,.lto_level=lto?opt_arg:NULL,.thin_lto=thin_lto,.thin_jobs=workers,.debug=debug,.objects=link+1+(pgo?1:0)+(pgo&&!profile?1:0),.object_count=unit_count,\n'
                                 '        '
                                 '.pgo=pgo,.profile=profile,.profile_digest=profile?profile_digest:NULL,\n'
                                 '        .inputs=links,.input_count=link_count};\n'
                                 '      if(link_cache_dir) {\n'
                                 '        '
                                 'if(runtime_set||(named_library&&!depfile)||!link_cache_prepare(&request,arena,&record))\n',
                                 '      struct LinkCacheRequest '
                                 'request={.directory=link_cache_dir,.stamp=link_stamp,.dependency_file=depfile,.output=output,.pdb=pdb,\n'
                                 '#ifdef _WIN32\n'
                                 '        .coff_dependencies=depfile!=NULL,\n'
                                 '#endif\n'
                                 '        '
                                 '.driver=toolchain.clang,.runtime=runtime,.lto_level=lto?opt_arg:NULL,.thin_lto=thin_lto,.thin_jobs=workers,.debug=debug,.objects=link+1+(pgo?1:0)+(pgo&&!profile?1:0),.object_count=unit_count,\n'
                                 '        '
                                 '.pgo=pgo,.profile=profile,.profile_digest=profile?profile_digest:NULL,\n'
                                 '        .inputs=links,.input_count=link_count};\n'
                                 '      if(link_cache_dir) {\n'
                                 '        '
                                 'if(runtime_set||(named_library&&!depfile)||!link_cache_prepare(&request,arena,&record))\n']]),
 'tests/test_compiler_dependencies.py': ('created',
                                         (('a3e2d81a99a36118d72a2c868f8d2d76c292b8378a7ac915d851c39c504dc30f',),
                                          '#!/usr/bin/env python3\n'
                                          '"""Native dependency scanner and relocation tests (no LLVM '
                                          'headers required)."""\n'
                                          'import importlib.util\n'
                                          'import os\n'
                                          'from pathlib import Path\n'
                                          'import shutil\n'
                                          'import subprocess\n'
                                          'import sys\n'
                                          'import tempfile\n'
                                          'import unittest\n'
                                          '\n'
                                          'ROOT = Path(__file__).resolve().parents[1]\n'
                                          'spec = '
                                          "importlib.util.spec_from_file_location('bundle_dependencies', "
                                          "ROOT / 'tools/bundle_compiler_dependencies.py')\n"
                                          'bundler = importlib.util.module_from_spec(spec)\n'
                                          'spec.loader.exec_module(bundler)\n'
                                          '\n'
                                          '\n'
                                          'class DependencyTests(unittest.TestCase):\n'
                                          '    def test_llvm_name_and_system_policy(self):\n'
                                          "        for name in ('LLVM-C.dll', 'libLLVM.so.23', "
                                          "'libclang-cpp.so.23', 'libLTO.dylib'):\n"
                                          '            self.assertTrue(bundler.llvm_name(name))\n'
                                          "        self.assertFalse(bundler.llvm_name('libc.so.6'))\n"
                                          '        '
                                          "self.assertFalse(bundler.system_library(Path('/usr/lib/libLLVM.so.23')))\n"
                                          "        if sys.platform.startswith('linux'):\n"
                                          '            '
                                          "self.assertTrue(bundler.system_library(Path('/usr/lib/x86_64-linux-gnu/libc.so.6')))\n"
                                          '            '
                                          "self.assertFalse(bundler.system_library(Path('/usr/lib/llvm-23/lib/libRemarks.so')))\n"
                                          '\n'
                                          '    def test_collision_rejected(self):\n'
                                          '        with tempfile.TemporaryDirectory() as temp:\n'
                                          "            a, b = (Path(temp) / name for name in ('a', 'b'))\n"
                                          "            a.write_bytes(b'one'); b.write_bytes(b'two')\n"
                                          '            with self.assertRaisesRegex(ValueError, '
                                          "'Conflicting'):\n"
                                          '                bundler.copy_file(a, b)\n'
                                          "            self.assertEqual(b.read_bytes(), b'two')\n"
                                          '\n'
                                          '    def test_metadata_validation(self):\n'
                                          '        with tempfile.TemporaryDirectory() as temp:\n'
                                          '            build = Path(temp)\n'
                                          '            (build / '
                                          "'ultima-distribution-Release.txt').write_text('invalid\\n')\n"
                                          "            with self.assertRaisesRegex(ValueError, 'metadata'):\n"
                                          "                bundler.metadata(build, 'Release')\n"
                                          '\n'
                                          "    @unittest.skipUnless(sys.platform.startswith('linux') and "
                                          'all(shutil.which(t) for t in\n'
                                          "        ('cmake', 'clang', 'ld.lld', 'readelf', 'objdump')), "
                                          "'requires native Linux Clang/LLD tools')\n"
                                          '    def test_native_bundle_and_relocate(self):\n'
                                          '        # Real Clang/LLD and native shared objects. The compiler '
                                          'stand-ins do\n'
                                          '        # not require LLVM development headers; production smoke '
                                          'tests are separate.\n'
                                          "        clang = Path(shutil.which('clang')).absolute()\n"
                                          "        if not (clang.parent / 'ld.lld').is_file():\n"
                                          "            self.skipTest('Clang and LLD must be in the same "
                                          "directory')\n"
                                          '        import re\n'
                                          "        major = re.search(r'clang version (\\d+)', "
                                          "bundler.run(clang, '--version')).group(1)\n"
                                          "        if not re.search(r'LLD ' + major + r'\\.', "
                                          "bundler.run(clang.parent / 'ld.lld', '--version')):\n"
                                          "            self.skipTest('Clang and LLD versions must match')\n"
                                          "        with tempfile.TemporaryDirectory(prefix='ultima native "
                                          "bundle ') as temp:\n"
                                          '            work = Path(temp)\n'
                                          '            source, build, stage, output = (work / n for n in '
                                          "('source', 'build', 'stage', 'bundle'))\n"
                                          '            source.mkdir()\n'
                                          "            (source / 'dep.c').write_text('int dep(void) {return "
                                          "41;}\\n')\n"
                                          "            (source / 'llvm.c').write_text('extern int dep(void); "
                                          "int llvm(void) {return dep()+1;}\\n')\n"
                                          "            (source / 'main.c').write_text('extern int "
                                          "llvm(void); int main(void) {return llvm();}\\n')\n"
                                          '            (source / '
                                          "'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION "
                                          '3.21)\n'
                                          'project(BundleFixture LANGUAGES C)\n'
                                          'set(CMAKE_LIBRARY_OUTPUT_DIRECTORY '
                                          '"${CMAKE_BINARY_DIR}/native-libs")\n'
                                          'add_library(ultima_fixture_dependency SHARED dep.c)\n'
                                          'add_library(LLVM-C SHARED llvm.c)\n'
                                          'target_link_libraries(LLVM-C PRIVATE ultima_fixture_dependency)\n'
                                          'set_target_properties(LLVM-C PROPERTIES BUILD_RPATH_USE_ORIGIN '
                                          'TRUE SOVERSION 1)\n'
                                          'add_executable(Ultima main.c)\n'
                                          'add_executable(UltimaBuild main.c)\n'
                                          'target_link_libraries(Ultima PRIVATE LLVM-C)\n'
                                          'target_link_libraries(UltimaBuild PRIVATE LLVM-C)\n'
                                          'set(LLVM_TOOLS_BINARY_DIR "${FIXTURE_CLANG_DIR}")\n'
                                          'set(LLVM_PACKAGE_VERSION "${FIXTURE_LLVM_VERSION}.0.0")\n'
                                          'set(ultima_runtime_object '
                                          '"${CMAKE_BINARY_DIR}/ultima-runtime.obj")\n'
                                          'file(WRITE "${ultima_runtime_object}" "fixture runtime")\n'
                                          'include("${ULTIMA_SOURCE}/cmake/UltimaInstall.cmake")\n'
                                          'include("${ULTIMA_SOURCE}/cmake/UltimaDistribution.cmake")\n'
                                          "''')\n"
                                          "            bundler.run('cmake', '-S', source, '-B', build, "
                                          "'-DCMAKE_BUILD_TYPE=Release',\n"
                                          "                        '-DCMAKE_C_COMPILER=' + str(clang), "
                                          "'-DULTIMA_SOURCE=' + str(ROOT),\n"
                                          "                        '-DFIXTURE_CLANG_DIR=' + "
                                          "str(clang.parent), '-DFIXTURE_LLVM_VERSION=' + major)\n"
                                          "            bundler.run('cmake', '--build', build)\n"
                                          "            bundler.run('cmake', '--install', build, '--prefix', "
                                          "stage, '--component', 'UltimaToolchain')\n"
                                          "            notice = work / 'fixture-license.txt'; "
                                          "notice.write_text('Test fixture notice\\n')\n"
                                          "            with self.assertRaisesRegex(ValueError, 'license'):\n"
                                          "                bundler.bundle(build, 'Release', stage, output, "
                                          '[])\n'
                                          '            self.assertFalse(output.exists())\n'
                                          "            self.assertFalse((stage / 'bin/clang').exists())\n"
                                          '            # Verify failure on a missing transitive dependency, '
                                          'not just on a missing input.\n'
                                          '            dep = build / '
                                          "'native-libs/libultima_fixture_dependency.so'\n"
                                          "            hidden = dep.with_suffix('.hidden'); "
                                          'dep.rename(hidden)\n'
                                          '            try:\n'
                                          '                with self.assertRaisesRegex(ValueError, '
                                          "'Unresolved dependencies'):\n"
                                          "                    bundler.bundle(build, 'Release', stage, "
                                          'output, [notice])\n'
                                          '                self.assertFalse(output.exists())\n'
                                          '            finally:\n'
                                          '                hidden.rename(dep)\n'
                                          "            bundler.bundle(build, 'Release', stage, output, "
                                          '[notice])\n'
                                          "            self.assertFalse((stage / 'bin/clang').exists())\n"
                                          '            self.assertEqual((output / '
                                          "'share/licenses/llvm/1-fixture-license.txt').read_bytes(), "
                                          'notice.read_bytes())\n'
                                          '            self.assertTrue((output / '
                                          "'lib/libLLVM-C.so.1').is_file())\n"
                                          '            self.assertTrue((output / '
                                          "'lib/libultima_fixture_dependency.so').is_file())\n"
                                          "            moved = work / 'different installation'; "
                                          'output.rename(moved)\n'
                                          '            shutil.rmtree(build)\n'
                                          "            for name in ('Ultima', 'UltimaBuild'):\n"
                                          '                self.assertEqual(subprocess.run([str(moved / '
                                          "'bin' / name)], cwd=source,\n"
                                          '                                                '
                                          'timeout=10).returncode, 42)\n'
                                          '            # Use the real packaged driver, resource headers and '
                                          'LLD to link.\n'
                                          "            (source / 'program.c').write_text('#include "
                                          "<stddef.h>\\nint main(void) {return sizeof(size_t)>0?0:1;}\\n')\n"
                                          "            program = source / 'program'\n"
                                          "            bundler.run(moved / 'bin/clang', '-fuse-ld=lld', "
                                          "source / 'program.c', '-o', program)\n"
                                          '            self.assertEqual(subprocess.run([str(program)], '
                                          'timeout=10).returncode, 0)\n'
                                          '\n'
                                          '\n'
                                          "if __name__ == '__main__':\n"
                                          '    unittest.main()\n')),
 'tests/test_compiler_installation.py': ('created',
                                         (('1cd62ce47b99570c0281c5dafb549354ab3fd9c2a50ca0cbdba1368fdfd72b81',),
                                          '#!/usr/bin/env python3\n'
                                          '"""Exercise the actual CMake install rules without needing LLVM '
                                          'development headers."""\n'
                                          'import os\n'
                                          'from pathlib import Path\n'
                                          'import shutil\n'
                                          'import subprocess\n'
                                          'import tempfile\n'
                                          'import unittest\n'
                                          '\n'
                                          'ROOT = Path(__file__).resolve().parents[1]\n'
                                          "CMAKE = shutil.which('cmake')\n"
                                          '\n'
                                          '\n'
                                          "@unittest.skipUnless(CMAKE, 'requires CMake and a native C "
                                          "compiler')\n"
                                          'class CompilerInstallationTests(unittest.TestCase):\n'
                                          '    def test_install_and_relocate(self):\n'
                                          "        with tempfile.TemporaryDirectory(prefix='ultima install "
                                          "') as temp:\n"
                                          '            work = Path(temp)\n'
                                          "            source = work / 'fixture source'\n"
                                          '            source.mkdir()\n'
                                          "            build = work / 'fixture build'\n"
                                          "            stage = work / 'initial stage'\n"
                                          "            moved = work / 'moved installation'\n"
                                          "            (source / 'main.c').write_text('int main(void) { "
                                          "return 0; }\\n')\n"
                                          '            # These stand-in targets exercise the real '
                                          'installation module;\n'
                                          '            # full compiler and runtime execution are separate '
                                          'native tests.\n'
                                          '            (source / '
                                          "'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION "
                                          '3.16)\n'
                                          'project(InstallFixture LANGUAGES C)\n'
                                          'add_executable(Ultima main.c)\n'
                                          'add_executable(UltimaBuild main.c)\n'
                                          'set(ultima_runtime_object '
                                          '"${CMAKE_CURRENT_BINARY_DIR}/ultima-runtime.obj")\n'
                                          'file(WRITE "${ultima_runtime_object}" "fixture-runtime-object")\n'
                                          'include("${ULTIMA_SOURCE}/cmake/UltimaInstall.cmake")\n'
                                          "''')\n"
                                          '\n'
                                          '            def run(*args):\n'
                                          '                result = subprocess.run([CMAKE, *map(str, args)], '
                                          'capture_output=True,\n'
                                          '                                        text=True, timeout=120)\n'
                                          '                self.assertEqual(result.returncode, 0, '
                                          'result.stdout + result.stderr)\n'
                                          '\n'
                                          "            run('-S', source, '-B', build, "
                                          "'-DCMAKE_BUILD_TYPE=Release',\n"
                                          "                '-DULTIMA_SOURCE=' + ROOT.as_posix())\n"
                                          "            run('--build', build, '--config', 'Release')\n"
                                          "            run('--install', build, '--config', 'Release', "
                                          "'--prefix', stage,\n"
                                          "                '--component', 'UltimaToolchain')\n"
                                          '            stage.rename(moved)\n'
                                          "            suffix = '.exe' if os.name == 'nt' else ''\n"
                                          "            runtime = moved / 'lib/ultima'\n"
                                          '            expected = {\n'
                                          "                'LICENSE': ROOT / 'LICENSE',\n"
                                          "                'share/doc/ultima/compiler-installation.md': ROOT "
                                          "/ 'docs/compiler-installation.md',\n"
                                          "                'share/doc/ultima/hello.ult': ROOT / "
                                          "'examples/release_hello.ult',\n"
                                          "                'lib/ultima/ultima-runtime.obj': build / "
                                          "'ultima-runtime.obj',\n"
                                          "                'lib/ultima/src/runtime.c': ROOT / "
                                          "'src/runtime.c',\n"
                                          "                'lib/ultima/include/ultima_base.h': ROOT / "
                                          "'include/ultima_base.h',\n"
                                          "                'lib/ultima/include/cpu_features.h': ROOT / "
                                          "'include/cpu_features.h',\n"
                                          '            }\n'
                                          "            for path in (ROOT / 'lib').iterdir():\n"
                                          "                if path.is_file() and path.suffix in ('.hult', "
                                          "'.h', '.c'):\n"
                                          "                    expected['lib/ultima/lib/' + path.name] = "
                                          'path\n'
                                          '            for name, original in expected.items():\n'
                                          '                self.assertEqual((moved / name).read_bytes(), '
                                          'original.read_bytes(), name)\n'
                                          "            binaries = {'bin/' + name + suffix for name in "
                                          "('Ultima', 'UltimaBuild')}\n"
                                          '            self.assertEqual({p.relative_to(moved).as_posix() for '
                                          "p in moved.rglob('*') if p.is_file()},\n"
                                          '                             set(expected) | binaries)\n'
                                          '            for name in binaries:\n'
                                          '                self.assertEqual(subprocess.run([str(moved / '
                                          'name)], cwd=source,\n'
                                          '                                                '
                                          'timeout=10).returncode, 0)\n'
                                          '            # Installed runtime-source includes must still reach '
                                          'their headers.\n'
                                          '            self.assertTrue((runtime / '
                                          "'src/../include/ultima_base.h').is_file())\n"
                                          '\n'
                                          '\n'
                                          "if __name__ == '__main__':\n"
                                          '    unittest.main()\n')),
 'tests/test_compiler_package.py': ('created',
                                    (('8401c0942bc23b1758de0583c64cfad4a5a5ac346b5969d76c0be3b0d3916392',),
                                     '#!/usr/bin/env python3\n'
                                     '"""Archive safety, extraction, and smoke-gate contracts without LLVM '
                                     'headers."""\n'
                                     'import importlib.util\n'
                                     'import os\n'
                                     'from pathlib import Path\n'
                                     'import shutil\n'
                                     'import subprocess\n'
                                     'import tempfile\n'
                                     'import unittest\n'
                                     'from unittest.mock import patch\n'
                                     'import zipfile\n'
                                     '\n'
                                     'ROOT = Path(__file__).resolve().parents[1]\n'
                                     "spec = importlib.util.spec_from_file_location('package_compiler', "
                                     "ROOT/'tools/package_compiler.py')\n"
                                     'pack = importlib.util.module_from_spec(spec)\n'
                                     'spec.loader.exec_module(pack)\n'
                                     '\n'
                                     '\n'
                                     'class PackageTests(unittest.TestCase):\n'
                                     '    def setUp(self):\n'
                                     "        self.temp = tempfile.TemporaryDirectory(prefix='ultima archive "
                                     "tests ')\n"
                                     '        self.addCleanup(self.temp.cleanup)\n'
                                     '        self.root = Path(self.temp.name)\n'
                                     "        self.bundle = self.root/'bundle'\n"
                                     '        self.bundle.mkdir()\n'
                                     '\n'
                                     "    def file(self, name, data=b'fixture', mode=0o644):\n"
                                     '        path = self.bundle/name\n'
                                     '        path.parent.mkdir(parents=True, exist_ok=True)\n'
                                     '        path.write_bytes(data)\n'
                                     '        path.chmod(mode)\n'
                                     '        return path\n'
                                     '\n'
                                     '    def fixture(self):\n'
                                     "        for name in ['LICENSE', 'lib/ultima/ultima-runtime.obj', "
                                     "'lib/ultima/src/runtime.c',\n"
                                     "                     'lib/ultima/include/ultima_base.h', "
                                     "'lib/ultima/include/cpu_features.h',\n"
                                     "                     'lib/ultima/lib/math.hult', "
                                     "'lib/ultima/lib/vector_math.hult',\n"
                                     "                     'share/doc/ultima/compiler-installation.md', "
                                     "'lib/clang/23/include/stddef.h',\n"
                                     "                     'share/licenses/llvm/LICENSE.txt',\n"
                                     "                     'bin/LLVM-C.dll' if os.name == 'nt' else "
                                     "'lib/libLLVM-C.so']:\n"
                                     '            self.file(name)\n'
                                     "        self.file('share/doc/ultima/hello.ult', "
                                     "(ROOT/'examples/release_hello.ult').read_bytes())\n"
                                     "        for name in ['Ultima'+pack.SUFFIX, 'UltimaBuild'+pack.SUFFIX,\n"
                                     "                     'clang'+pack.SUFFIX, pack.LINKER]:\n"
                                     "            self.file('bin/'+name, mode=0o755)\n"
                                     '\n'
                                     '    def test_both_formats_roundtrip(self):\n'
                                     '        self.fixture()\n'
                                     "        self.file('lib/space name.hult', b'a\\0b\\xff')\n"
                                     '        files = pack.inventory(self.bundle)\n'
                                     '        pack.require_bundle(files)\n'
                                     "        for ext in ('.zip', '.tar.gz'):\n"
                                     "            out = self.root/('archive'+ext)\n"
                                     '            pack.write_archive(self.bundle, out, files)\n'
                                     "            dest = self.root/('relocated'+ext)\n"
                                     '            pack.extract_verified(out, dest, files)\n'
                                     '            self.assertEqual(pack.inventory(dest), files)\n'
                                     '\n'
                                     "    @unittest.skipUnless(os.name != 'nt' and shutil.which('clang'), "
                                     "'requires native Unix Clang')\n"
                                     '    def test_native_executable_archive_roundtrip(self):\n'
                                     "        source = self.root/'probe.c'\n"
                                     "        source.write_text('#include <stdio.h>\\nint "
                                     'main(void){puts("42");return 0;}\\n\')\n'
                                     "        program = self.bundle/'probe'\n"
                                     "        subprocess.run([shutil.which('clang'), str(source), '-o', "
                                     'str(program)], check=True, timeout=60)\n'
                                     '        files = pack.inventory(self.bundle)\n'
                                     "        archive = self.root/'native.tar.gz'\n"
                                     '        pack.write_archive(self.bundle, archive, files)\n'
                                     "        dest = self.root/'moved native'\n"
                                     '        pack.extract_verified(archive, dest, files)\n'
                                     '        shutil.rmtree(self.bundle)\n'
                                     "        result = subprocess.run([str(dest/'probe')], cwd=self.root, "
                                     'capture_output=True, text=True, timeout=20)\n'
                                     '        self.assertEqual((result.returncode, result.stdout.strip()), '
                                     "(0, '42'))\n"
                                     '\n'
                                     '    def test_archive_member_tampering(self):\n'
                                     "        self.file('file', b'original')\n"
                                     '        files = pack.inventory(self.bundle)\n'
                                     "        out = self.root/'bad.zip'\n"
                                     "        with zipfile.ZipFile(out, 'w') as archive:\n"
                                     "            info = zipfile.ZipInfo('ultima/../escape')\n"
                                     '            info.create_system = 3\n'
                                     '            info.external_attr = 0o100644 << 16\n'
                                     "            archive.writestr(info, b'bad')\n"
                                     "        with self.assertRaisesRegex(ValueError, 'Unexpected'):\n"
                                     "            pack.extract_verified(out, self.root/'dest', files)\n"
                                     "        self.assertFalse((self.root/'escape').exists())\n"
                                     "        with zipfile.ZipFile(out, 'w') as archive:\n"
                                     "            info.filename = 'ultima/file'\n"
                                     "            archive.writestr(info, b'changed!')\n"
                                     "        with self.assertRaisesRegex(ValueError, 'content mismatch'):\n"
                                     "            pack.extract_verified(out, self.root/'dest2', files)\n"
                                     '\n'
                                     '    def test_nonportable_names(self):\n'
                                     "        for name in ('x/NUL.ult', 'COM1.txt', '../x', 'x\\\\y', "
                                     "'x:foo', 'a. ', 'a//b'):\n"
                                     '            with self.subTest(name=name), '
                                     'self.assertRaises(ValueError):\n'
                                     '                pack.portable_name(name)\n'
                                     "        self.assertEqual(pack.portable_name('lib/path with "
                                     "spaces.hult'), None)\n"
                                     '\n'
                                     "    @unittest.skipIf(os.name == 'nt', 'Windows symlinks require "
                                     "special permission')\n"
                                     '    def test_symlink_and_case_collision(self):\n'
                                     "        self.file('A')\n"
                                     "        link = self.bundle/'alias'\n"
                                     "        link.symlink_to(self.bundle/'A')\n"
                                     "        with self.assertRaisesRegex(ValueError, 'Symlink'):\n"
                                     '            pack.inventory(self.bundle)\n'
                                     '        link.unlink()\n'
                                     "        self.file('a')\n"
                                     '        if len(list(self.bundle.iterdir())) == 2:\n'
                                     "            with self.assertRaisesRegex(ValueError, 'collision'):\n"
                                     '                pack.inventory(self.bundle)\n'
                                     '\n'
                                     '    def test_fail_closed_publication(self):\n'
                                     '        self.fixture()\n'
                                     "        output = self.root/'out'\n"
                                     "        with patch.object(pack, 'smoke', side_effect=ValueError('wrong "
                                     "program output')):\n"
                                     "            with self.assertRaisesRegex(ValueError, 'wrong program "
                                     "output'):\n"
                                     "                pack.package(self.bundle, output, '0.1.0')\n"
                                     '        self.assertEqual(list(output.iterdir()), [])\n'
                                     '        original = pack.inventory(self.bundle)\n'
                                     '        def smoke(bundle, work):\n'
                                     '            self.assertNotEqual(bundle, self.bundle)\n'
                                     '            self.assertEqual(pack.inventory(bundle), original)\n'
                                     '            self.assertFalse(work.is_relative_to(self.bundle))\n'
                                     "        with patch.object(pack, 'smoke', side_effect=smoke) as check:\n"
                                     "            archive = pack.package(self.bundle, output, '0.1.0')\n"
                                     '            check.assert_called_once()\n'
                                     '            before = archive.read_bytes()\n'
                                     "            with self.assertRaisesRegex(ValueError, 'already "
                                     "exists'):\n"
                                     "                pack.package(self.bundle, output, '0.1.0')\n"
                                     '            self.assertEqual(archive.read_bytes(), before)\n'
                                     '        self.assertEqual(pack.inventory(self.bundle), original)\n'
                                     '\n'
                                     '    def test_missing_component_and_invalid_version(self):\n'
                                     '        self.fixture()\n'
                                     "        (self.bundle/'lib/ultima/ultima-runtime.obj').unlink()\n"
                                     "        with self.assertRaisesRegex(ValueError, 'runtime.obj'):\n"
                                     "            pack.package(self.bundle, self.root/'out', '0.1.0')\n"
                                     "        for version in ('v0.1.0', '../x', '01.1.0', '0.1', '0.1.0-'):\n"
                                     '            with self.assertRaises(ValueError):\n'
                                     '                pack.archive_name(version)\n'
                                     '\n'
                                     '    def test_smoke_contract(self):\n'
                                     '        self.fixture()\n'
                                     "        work = self.root/'project'\n"
                                     '        calls = []\n'
                                     '        def run(cwd, env, *args, failure=False):\n'
                                     '            calls.append((args, failure))\n'
                                     '            self.assertEqual(cwd, work)\n'
                                     "            if '-print-resource-dir' in args:\n"
                                     '                return subprocess.CompletedProcess(args, 0, '
                                     "str(self.bundle/'lib/clang/23')+'\\n', '')\n"
                                     "            if '-o' in args:\n"
                                     "                (cwd/args[args.index('-o')+1]).write_bytes(b'native "
                                     "fixture')\n"
                                     "            if '--depfile' in args:\n"
                                     "                (cwd/'single.d').write_text('single.obj: "
                                     "value.hult\\n')\n"
                                     "            stdout = 'Hello, world!\\n' if Path(args[0]).name == "
                                     "'hello'+pack.SUFFIX else '42\\n'\n"
                                     '            return subprocess.CompletedProcess(args, int(failure), '
                                     'stdout,\n'
                                     "                'unknown identifier: missing_release_symbol' if "
                                     "failure else '')\n"
                                     "        with patch.object(pack, 'run', side_effect=run):\n"
                                     '            pack.smoke(self.bundle, work)\n'
                                     '        self.assertEqual(len([args for args, failure in calls if '
                                     'failure]), 1)\n'
                                     "        self.assertTrue(any('--runtime-source' in args for args, _ in "
                                     'calls))\n'
                                     "        self.assertTrue(any('-j' in args for args, _ in calls))\n"
                                     "        self.assertTrue(any('math.ult' in args for args, _ in calls))\n"
                                     "        self.assertEqual((work/'lib/math.hult').read_bytes(), "
                                     "b'fixture')\n"
                                     "        self.assertEqual((work/'hello.ult').read_bytes(), "
                                     "(ROOT/'examples/release_hello.ult').read_bytes())\n"
                                     "        self.assertTrue(any('hello.ult' in args and '--check' in args "
                                     'for args, _ in calls))\n'
                                     "        self.assertTrue(any(Path(args[0]).name == 'hello'+pack.SUFFIX "
                                     'for args, _ in calls))\n'
                                     '\n'
                                     '    def test_missing_shipped_example_rejected(self):\n'
                                     '        self.fixture()\n'
                                     "        (self.bundle/'share/doc/ultima/hello.ult').unlink()\n"
                                     "        with self.assertRaisesRegex(ValueError, 'hello.ult'):\n"
                                     "            pack.package(self.bundle, self.root/'out', '0.1.0')\n"
                                     '\n'
                                     '    def test_environment_sanitization(self):\n'
                                     '        with patch.dict(os.environ, '
                                     "{'ULTIMA_TEST':'bad','LD_PRELOAD':'bad', 'DYLD_LIBRARY_PATH':'bad', "
                                     "'INCLUDE':'sdk'}):\n"
                                     '            env = pack.clean_environment()\n'
                                     "        self.assertNotIn('ULTIMA_TEST', env)\n"
                                     "        self.assertNotIn('LD_PRELOAD', env)\n"
                                     "        self.assertNotIn('DYLD_LIBRARY_PATH', env)\n"
                                     "        self.assertEqual(env['INCLUDE'], 'sdk')\n"
                                     '\n'
                                     '\n'
                                     "if __name__ == '__main__':\n"
                                     '    unittest.main()\n')),
 'tests/test_compiler_release_build.py': ('created',
                                          (('051cf7b2ef24a471c982664b2f7251fca3aa812fca12a8e53ec99cd29c907cdf',),
                                           '#!/usr/bin/env python3\n'
                                           '"""Check release orchestration without downloading the LLVM '
                                           'SDK."""\n'
                                           'import hashlib\n'
                                           'import os\n'
                                           'from pathlib import Path\n'
                                           'import shutil\n'
                                           'import subprocess\n'
                                           'import sys\n'
                                           'import tempfile\n'
                                           'import unittest\n'
                                           'from unittest.mock import patch\n'
                                           '\n'
                                           'ROOT = Path(__file__).resolve().parents[1]\n'
                                           "sys.path.insert(0, str(ROOT / 'tools'))\n"
                                           'import build_compiler_release as release\n'
                                           '\n'
                                           '\n'
                                           'class ReleaseBuildTests(unittest.TestCase):\n'
                                           '    def setUp(self):\n'
                                           "        temp = tempfile.TemporaryDirectory(prefix='ultima "
                                           "release build ')\n"
                                           '        self.addCleanup(temp.cleanup)\n'
                                           '        self.root = Path(temp.name)\n'
                                           "        self.prefix = self.root / 'sdk'\n"
                                           '        self.target = release.package_compiler.native_target()\n'
                                           "        self.work = self.root / 'new release'\n"
                                           "        self.version = '0.1.0-dev'\n"
                                           '        self.config = self.prefix / '
                                           "'lib/cmake/llvm/LLVMConfig.cmake'\n"
                                           "        self.clang = self.prefix / 'bin' / ('clang' + "
                                           'release.package_compiler.SUFFIX)\n'
                                           "        self.library = self.prefix / 'lib' / 'fixture-library'\n"
                                           '        for path in (self.config, self.clang, self.library, '
                                           "self.prefix / 'include/llvm-c/Core.h',\n"
                                           "                     self.prefix / 'bin' / "
                                           'release.package_compiler.LINKER):\n'
                                           '            path.parent.mkdir(parents=True, exist_ok=True)\n'
                                           "            path.write_bytes(b'fixture')\n"
                                           "        if os.name == 'nt':\n"
                                           '            (self.prefix / '
                                           "'bin/llvm-objdump.exe').write_bytes(b'fixture')\n"
                                           "        (self.prefix / 'LICENSE.TXT').write_text('Apache License "
                                           "with LLVM Exceptions\\n')\n"
                                           '\n'
                                           '    def test_pins_and_digest(self):\n'
                                           '        self.assertEqual(set(release.LLVM_ARCHIVES), '
                                           "{'windows-x64', 'linux-x64', 'macos-arm64'})\n"
                                           '        for name, digest in release.LLVM_ARCHIVES.values():\n'
                                           '            self.assertIn(release.LLVM_VERSION, name)\n'
                                           "            self.assertRegex(digest, r'^[0-9a-f]{64}$')\n"
                                           "        file = self.root / 'download'\n"
                                           "        file.write_bytes(b'good')\n"
                                           "        expected = hashlib.sha256(b'good').hexdigest()\n"
                                           '        release.check_digest(file, expected)\n'
                                           "        file.write_bytes(b'bad')\n"
                                           "        with self.assertRaisesRegex(ValueError, 'SHA-256 "
                                           "mismatch'):\n"
                                           '            release.check_digest(file, expected)\n'
                                           '\n'
                                           '    def test_never_unpack_bad_download(self):\n'
                                           "        target = 'linux-x64'\n"
                                           "        work = self.root / 'download work'; work.mkdir()\n"
                                           '        calls = []\n'
                                           '        def run(*args, **kw):\n'
                                           '            calls.append(args)\n'
                                           "            Path(args[args.index('--output') + "
                                           "1]).write_bytes(b'corrupt')\n"
                                           "        with patch.object(release, 'run', side_effect=run):\n"
                                           "            with self.assertRaisesRegex(ValueError, 'SHA-256 "
                                           "mismatch'):\n"
                                           '                release.provision(target, work)\n'
                                           '        self.assertEqual(len(calls), 1)\n'
                                           "        self.assertFalse((work / 'llvm-sdk').exists())\n"
                                           '\n'
                                           '    def test_sdk_and_notices(self):\n'
                                           '        self.assertEqual(release.find_llvm(self.root), '
                                           'self.prefix.resolve())\n'
                                           '        self.assertEqual(release.find_llvm(self.prefix), '
                                           'self.prefix.resolve())\n'
                                           '        self.assertEqual(release.require_sdk(self.prefix), '
                                           '(self.config, self.clang))\n'
                                           '        self.assertEqual(release.license_files(self.prefix), '
                                           "[self.prefix / 'LICENSE.TXT'])\n"
                                           "        (self.prefix / 'LICENSE.TXT').unlink()\n"
                                           "        with self.assertRaisesRegex(ValueError, 'No LLVM "
                                           "redistribution license'):\n"
                                           '            release.license_files(self.prefix)\n'
                                           '        self.clang.unlink()\n'
                                           "        with self.assertRaisesRegex(ValueError, 'Missing LLVM "
                                           "development SDK component'):\n"
                                           '            release.require_sdk(self.prefix)\n'
                                           '        self.config.unlink()\n'
                                           "        with self.assertRaisesRegex(ValueError, 'Expected one "
                                           "LLVM development archive'):\n"
                                           '            release.find_llvm(self.root)\n'
                                           '\n'
                                           '    def test_invalid_input_does_not_create_work(self):\n'
                                           "        for target, version in [('wrong', self.version), "
                                           "(self.target, '../bad')]:\n"
                                           '            with self.assertRaises(ValueError):\n'
                                           '                release.build_release(target, version, '
                                           'self.work, self.prefix)\n'
                                           '            self.assertFalse(self.work.exists())\n'
                                           '        self.work.mkdir()\n'
                                           "        with self.assertRaisesRegex(ValueError, 'must not "
                                           "exist'):\n"
                                           '            release.build_release(self.target, self.version, '
                                           'self.work, self.prefix)\n'
                                           '\n'
                                           '    def fake_run(self, calls, fail=False, escaped=False):\n'
                                           '        def run(*args, env=None):\n'
                                           '            calls.append((list(map(str, args)), env.copy()))\n'
                                           "            if '-S' in args:\n"
                                           "                build = Path(args[args.index('-B') + 1]); "
                                           'build.mkdir()\n'
                                           "                library = self.root / 'outside' if escaped else "
                                           'self.library\n'
                                           "                lines = ['compiler', 'builder', str(self.clang), "
                                           'str(library),\n'
                                           '                         str(self.clang.parent), '
                                           'release.LLVM_VERSION]\n'
                                           '                (build / '
                                           "'ultima-distribution-Release.txt').write_text('\\n'.join(lines) "
                                           "+ '\\n')\n"
                                           "            if str(ROOT / 'tools/package_compiler.py') in "
                                           'map(str, args):\n'
                                           '                if fail:\n'
                                           '                    raise subprocess.CalledProcessError(1, '
                                           'args)\n'
                                           "                dist = Path(args[args.index('--output-dir') + "
                                           '1]); dist.mkdir()\n'
                                           '                (dist / '
                                           "release.package_compiler.archive_name(self.version)).write_bytes(b'archive "
                                           "fixture')\n"
                                           '        return run\n'
                                           '\n'
                                           '    def test_build_install_bundle_archive_order(self):\n'
                                           '        calls = []\n'
                                           "        with patch.object(release, 'run', "
                                           'side_effect=self.fake_run(calls)), patch.dict(os.environ, '
                                           "{'ULTIMA_TEST': 'bad', 'SDKROOT': 'native-sdk'}):\n"
                                           '            artifact = release.build_release(self.target, '
                                           'self.version, self.work, self.prefix)\n'
                                           '        self.assertEqual(len(calls), 7)\n'
                                           "        self.assertIn('-DULTIMA_PORTABLE_TOOLCHAIN=ON', "
                                           'calls[2][0])\n'
                                           "        self.assertIn('-DLLVM_DIR=' + "
                                           'self.config.parent.resolve().as_posix(), calls[2][0])\n'
                                           "        self.assertEqual(calls[3][0][-2:], ['Ultima', "
                                           "'UltimaBuild'])\n"
                                           "        self.assertIn('UltimaToolchain', calls[4][0])\n"
                                           "        self.assertIn('bundle_compiler_dependencies.py', "
                                           'calls[5][0][1])\n'
                                           "        self.assertIn('package_compiler.py', calls[6][0][1])\n"
                                           "        self.assertNotIn('ULTIMA_TEST', calls[6][1])\n"
                                           "        self.assertEqual(calls[6][1]['SDKROOT'], 'native-sdk')\n"
                                           "        self.assertNotEqual(calls[5][1]['PATH'], "
                                           "calls[6][1]['PATH'])\n"
                                           "        self.assertEqual(artifact.parent, self.work / 'dist')\n"
                                           '        self.assertTrue(artifact.is_file())\n'
                                           '\n'
                                           '    def test_failure_never_returns_artifact(self):\n'
                                           '        for fail, escaped in [(True, False), (False, True)]:\n'
                                           '            calls = []\n'
                                           "            with patch.object(release, 'run', "
                                           'side_effect=self.fake_run(calls, fail, escaped)), '
                                           "patch.dict(os.environ, {'SDKROOT': 'native-sdk'}):\n"
                                           '                with self.assertRaises((ValueError, '
                                           'subprocess.CalledProcessError)):\n'
                                           '                    release.build_release(self.target, '
                                           'self.version, self.work, self.prefix)\n'
                                           "            self.assertFalse((self.work / 'dist').exists())\n"
                                           '            if escaped:\n'
                                           '                self.assertEqual(len(calls), 5)\n'
                                           '            shutil.rmtree(self.work)\n'
                                           '\n'
                                           "    @unittest.skipUnless(os.name != 'nt' and "
                                           "shutil.which('cmake') and shutil.which('ninja') and "
                                           "shutil.which('clang'),\n"
                                           "                         'requires Unix CMake, Ninja and "
                                           "Clang')\n"
                                           '    def test_unix_shared_llvm_cmake_target(self):\n'
                                           '        # Exercise the actual production CMake configuration '
                                           'using a stand-in\n'
                                           '        # exported LLVM target. This is configuration-only, not '
                                           'native linking.\n'
                                           "        self.config.write_text('set(LLVM_PACKAGE_VERSION "
                                           "23.1.4)\\n'\n"
                                           "                               'add_library(LLVM SHARED "
                                           "IMPORTED)\\n'\n"
                                           "                               'set_target_properties(LLVM "
                                           'PROPERTIES IMPORTED_LOCATION "\' + self.library.as_posix() + '
                                           '\'")\\n\')\n'
                                           "        command = ['cmake', '-S', str(ROOT), '-B', "
                                           "str(self.work), '-G', 'Ninja',\n"
                                           "                   '-DCMAKE_C_COMPILER=' + "
                                           "shutil.which('clang'), '-DCMAKE_BUILD_TYPE=Release',\n"
                                           "                   '-DBUILD_TESTING=OFF', "
                                           "'-DULTIMA_PORTABLE_TOOLCHAIN=ON', '-DLLVM_DIR=' + "
                                           'self.config.parent.as_posix()]\n'
                                           '        result = subprocess.run(command, capture_output=True, '
                                           'text=True, timeout=60)\n'
                                           '        self.assertEqual(result.returncode, 0, result.stdout + '
                                           'result.stderr)\n'
                                           '        lines = (self.work / '
                                           "'ultima-distribution-Release.txt').read_text().splitlines()\n"
                                           '        self.assertEqual(Path(lines[3]), self.library)\n'
                                           '        # A static-only SDK must not be accepted as a '
                                           'distributable dylib.\n'
                                           '        '
                                           "self.config.write_text(self.config.read_text().replace('SHARED "
                                           "IMPORTED', 'STATIC IMPORTED'))\n"
                                           '        result = subprocess.run(command, capture_output=True, '
                                           'text=True, timeout=60)\n'
                                           '        self.assertNotEqual(result.returncode, 0)\n'
                                           "        self.assertIn('shared LLVM', result.stdout + "
                                           'result.stderr)\n'
                                           '\n'
                                           '\n'
                                           "if __name__ == '__main__':\n"
                                           '    unittest.main()\n')),
 'tests/test_compiler_release_publish.py': ('created',
                                            (('8924b324e25c5636309c8c940a26c022ef4eb3ee55614a76b4704d1423ff5473',),
                                             '#!/usr/bin/env python3\n'
                                             '"""Exercise release gates without network access or a '
                                             'repository token."""\n'
                                             'import hashlib\n'
                                             'import json\n'
                                             'from pathlib import Path\n'
                                             'import subprocess\n'
                                             'import sys\n'
                                             'import tempfile\n'
                                             'import unittest\n'
                                             'from unittest.mock import patch\n'
                                             '\n'
                                             'sys.path.insert(0, str(Path(__file__).resolve().parents[1] / '
                                             "'tools'))\n"
                                             'import publish_compiler_release as release\n'
                                             'import package_compiler\n'
                                             '\n'
                                             '\n'
                                             'class PublishTests(unittest.TestCase):\n'
                                             '    def setUp(self):\n'
                                             "        temp = tempfile.TemporaryDirectory(prefix='ultima "
                                             "publish ')\n"
                                             '        self.addCleanup(temp.cleanup)\n'
                                             '        self.root = Path(temp.name)\n'
                                             "        self.artifacts = self.root / 'artifacts'\n"
                                             '        self.artifacts.mkdir()\n'
                                             "        self.output = self.root / 'release'\n"
                                             "        self.repo = 'example/ultima'\n"
                                             "        self.commit = 'a' * 40\n"
                                             "        self.version = '0.1.0'\n"
                                             "        self.tag = 'v' + self.version\n"
                                             '        self.make_artifacts()\n'
                                             '\n'
                                             '    def make_artifacts(self):\n'
                                             '        for target in release.TARGETS:\n'
                                             "            directory = self.artifacts / ('ultima-' + target)\n"
                                             '            directory.mkdir()\n'
                                             '            name = release.archive_name(self.version, target)\n'
                                             '            (directory / name).write_bytes(target.encode())\n'
                                             '            release.record(directory, self.version, target)\n'
                                             '\n'
                                             '    def publish(self):\n'
                                             '        return release.publish(self.repo, self.tag, '
                                             'self.commit, self.artifacts, self.output)\n'
                                             '\n'
                                             '    def test_tag_policy_and_archive_naming(self):\n'
                                             "        for tag in ('v0.1.0', 'v1.2.3-rc.1', 'v0.0.0-dev'):\n"
                                             '            version = release.version_for_tag(tag)\n'
                                             '            self.assertEqual(release.archive_name(version, '
                                             'package_compiler.native_target()),\n'
                                             '                             '
                                             'package_compiler.archive_name(version))\n'
                                             "        for tag in ('vscode-v0.62.0', 'bootstrap-v1', "
                                             "'v01.2.3', 'v1.2', '1.2.3',\n"
                                             "                    'v1.2.3\\n', 'v1.2.3+build', "
                                             "'v1.2.3/other'):\n"
                                             '            with self.subTest(tag=tag), '
                                             'self.assertRaises(ValueError):\n'
                                             '                release.version_for_tag(tag)\n'
                                             '\n'
                                             '    def test_exact_assets_and_checksums(self):\n'
                                             '        files = release.collect(self.artifacts, self.output, '
                                             'self.version)\n'
                                             '        self.assertEqual(len(files), 4)\n'
                                             '        lines = (self.output / '
                                             "'SHA256SUMS.txt').read_text().splitlines()\n"
                                             '        self.assertEqual(len(lines), 3)\n'
                                             '        for line in lines:\n'
                                             "            digest, name = line.split('  ')\n"
                                             '            self.assertEqual(hashlib.sha256((self.output / '
                                             'name).read_bytes()).hexdigest(), digest)\n'
                                             '        with self.assertRaises(FileExistsError):\n'
                                             '            release.collect(self.artifacts, self.output, '
                                             'self.version)\n'
                                             '\n'
                                             '    def '
                                             'test_missing_or_extra_artifact_refuses_before_gh(self):\n'
                                             "        target = self.artifacts / 'ultima-linux-x64'\n"
                                             "        target.rename(self.root / 'missing')\n"
                                             "        with patch.object(release, 'gh') as gh, "
                                             'self.assertRaises(ValueError):\n'
                                             '            self.publish()\n'
                                             '        gh.assert_not_called()\n'
                                             "        (self.root / 'missing').rename(target)\n"
                                             "        (target / 'extra.txt').write_text('unexpected')\n"
                                             "        with patch.object(release, 'gh') as gh, "
                                             'self.assertRaises(ValueError):\n'
                                             '            self.publish()\n'
                                             '        gh.assert_not_called()\n'
                                             '        self.assertFalse(self.output.exists())\n'
                                             '\n'
                                             '    def test_corrupt_archive_and_sidecar_refused(self):\n'
                                             "        target = self.artifacts / 'ultima-linux-x64'\n"
                                             '        archive = target / release.archive_name(self.version, '
                                             "'linux-x64')\n"
                                             '        original = archive.read_bytes()\n'
                                             "        archive.write_bytes(b'changed')\n"
                                             "        with self.assertRaisesRegex(ValueError, 'checksum "
                                             "mismatch'):\n"
                                             '            release.collect(self.artifacts, self.output, '
                                             'self.version)\n'
                                             '        archive.write_bytes(original)\n'
                                             '        (target / (archive.name + '
                                             "'.sha256')).write_text('wrong')\n"
                                             "        with self.assertRaisesRegex(ValueError, 'checksum "
                                             "record'):\n"
                                             '            release.collect(self.artifacts, self.output, '
                                             'self.version)\n'
                                             '        self.assertFalse(self.output.exists())\n'
                                             '\n'
                                             '    def test_tag_commit_and_annotated_tag(self):\n'
                                             "        with patch.object(release, 'api', side_effect=[\n"
                                             "                {'object': {'type': 'tag', 'sha': 'b' * 40}},\n"
                                             "                {'object': {'type': 'commit', 'sha': "
                                             'self.commit}}]) as api:\n'
                                             '            release.check_tag(self.repo, self.tag, '
                                             'self.commit)\n'
                                             '        self.assertEqual(api.call_count, 2)\n'
                                             "        with patch.object(release, 'api', "
                                             "return_value={'object': {'type': 'commit', 'sha': 'b' * "
                                             '40}}):\n'
                                             "            with self.assertRaisesRegex(ValueError, 'Remote "
                                             "tag'):\n"
                                             '                release.check_tag(self.repo, self.tag, '
                                             'self.commit)\n'
                                             '\n'
                                             '    def simulate(self, fail=None):\n'
                                             '        calls = []\n'
                                             '        def gh(*args):\n'
                                             '            calls.append(args)\n'
                                             "            if args[:2] == ('release', 'create'):\n"
                                             "                if fail == 'create':\n"
                                             '                    raise subprocess.CalledProcessError(1, '
                                             "'gh')\n"
                                             "                self.assertIn('--draft', args)\n"
                                             "                self.assertIn('--verify-tag', args)\n"
                                             "                self.assertEqual('--prerelease' in args, '-' "
                                             'in self.version)\n'
                                             "                return 'draft URL'\n"
                                             "            if args[:2] == ('release', 'view'):\n"
                                             "                return json.dumps({'databaseId': 123, "
                                             "'tagName': self.tag,\n"
                                             "                                   'isDraft': fail != "
                                             "'not-draft', 'isPrerelease': '-' in self.version})\n"
                                             "            if args[0] == 'api' and '/git/ref/' in args[1]:\n"
                                             "                moved = fail == 'moved' and any(c[:2] == "
                                             "('release', 'create') for c in calls)\n"
                                             "                return json.dumps({'object': {'type': "
                                             "'commit', 'sha': 'b' * 40 if moved else self.commit}})\n"
                                             "            if args[0] == 'api' and '/assets?' in args[1]:\n"
                                             "                assets = [{'name': p.name, 'size': "
                                             "p.stat().st_size, 'state': 'uploaded',\n"
                                             "                           'digest': 'sha256:' + "
                                             'release.file_hash(p)} for p in self.output.iterdir()]\n'
                                             "                if fail == 'bad-upload':\n"
                                             "                    assets[0]['digest'] = 'sha256:' + '0' * "
                                             '64\n'
                                             "                if fail == 'missing-upload':\n"
                                             '                    assets.pop()\n'
                                             '                return json.dumps(assets)\n'
                                             "            if args[:2] == ('release', 'edit'):\n"
                                             "                self.assertIn('--draft=false', args)\n"
                                             "                self.assertIn('--latest=false' if '-' in "
                                             "self.version else '--latest', args)\n"
                                             "                return 'release URL'\n"
                                             "            self.fail(f'Unexpected gh invocation: {args}')\n"
                                             "        with patch.object(release, 'gh', side_effect=gh):\n"
                                             '            if fail:\n'
                                             '                with self.assertRaises((ValueError, '
                                             'subprocess.CalledProcessError)):\n'
                                             '                    self.publish()\n'
                                             '            else:\n'
                                             '                self.publish()\n'
                                             '        return calls\n'
                                             '\n'
                                             '    def test_draft_then_verify_then_publish(self):\n'
                                             '        calls = self.simulate()\n'
                                             "        self.assertEqual(calls[-1][:2], ('release', 'edit'))\n"
                                             "        self.assertIn('/assets?', calls[-3][1])\n"
                                             "        self.assertIn('/git/ref/', calls[-2][1])\n"
                                             '\n'
                                             '    def test_prerelease_not_latest(self):\n'
                                             '        import shutil\n'
                                             '        shutil.rmtree(self.artifacts)\n'
                                             '        self.artifacts.mkdir()\n'
                                             "        self.version = '0.1.0-rc.1'\n"
                                             "        self.tag = 'v' + self.version\n"
                                             '        self.make_artifacts()\n'
                                             '        self.simulate()\n'
                                             '\n'
                                             '    def '
                                             'test_failed_upload_or_moved_tag_never_publishes(self):\n'
                                             '        import shutil\n'
                                             "        for failure in ('create', 'not-draft', 'bad-upload', "
                                             "'missing-upload', 'moved'):\n"
                                             '            with self.subTest(failure=failure):\n'
                                             '                if self.output.exists():\n'
                                             '                    shutil.rmtree(self.output)\n'
                                             '                calls = self.simulate(failure)\n'
                                             "                self.assertFalse(any(c[:2] == ('release', "
                                             "'edit') for c in calls))\n"
                                             '\n'
                                             '    def test_remote_asset_duplicate_and_size(self):\n'
                                             "        expected = {'a': (2, 'a' * 64), 'b': (3, 'b' * 64)}\n"
                                             "        a = {'name': 'a', 'size': 2, 'digest': 'sha256:' + 'a' "
                                             "* 64, 'state': 'uploaded'}\n"
                                             "        for assets in ([a, a], [a, {'name': 'b', 'size': 2, "
                                             "'digest': 'sha256:' + 'b' * 64, 'state': 'uploaded'}]):\n"
                                             '            with self.assertRaises(ValueError):\n'
                                             '                release.verify_uploaded(assets, expected)\n'
                                             '\n'
                                             '\n'
                                             "if __name__ == '__main__':\n"
                                             '    unittest.main()\n')),
 'tests/test_portable_toolchain.py': ('created',
                                      (('e72858eac4ccdd8e968726930942bf607f34b18955454a44fa258e6fb9361158',),
                                       '#!/usr/bin/env python3\n'
                                       '"""Native Linux driver relocation test, independent of LLVM '
                                       'development headers."""\n'
                                       'import os\n'
                                       'from pathlib import Path\n'
                                       'import shutil\n'
                                       'import subprocess\n'
                                       'import sys\n'
                                       'import tempfile\n'
                                       'import unittest\n'
                                       '\n'
                                       'ROOT = Path(__file__).resolve().parents[1]\n'
                                       "CLANG = shutil.which('clang')\n"
                                       '\n'
                                       '\n'
                                       "@unittest.skipUnless(sys.platform.startswith('linux') and CLANG, "
                                       "'requires Linux and Clang')\n"
                                       'class PortableToolchainTests(unittest.TestCase):\n'
                                       '    def test_relocated_driver(self):\n'
                                       "        with tempfile.TemporaryDirectory(prefix='ultima portable ') "
                                       'as temp:\n'
                                       '            work = Path(temp)\n'
                                       "            install = work / 'initial installation'\n"
                                       "            bin_dir = install / 'bin'\n"
                                       "            runtime = install / 'lib/ultima'\n"
                                       '            bin_dir.mkdir(parents=True)\n'
                                       "            (runtime / 'src').mkdir(parents=True)\n"
                                       "            (runtime / 'include').mkdir()\n"
                                       "            for name in ('ultima_base.h', 'cpu_features.h'):\n"
                                       "                shutil.copy2(ROOT / 'include' / name, runtime / "
                                       "'include' / name)\n"
                                       "            shutil.copy2(ROOT / 'src/runtime.c', runtime / "
                                       "'src/runtime.c')\n"
                                       "            subprocess.run([CLANG, '-c', str(runtime / "
                                       "'src/runtime.c'), '-o',\n"
                                       "                            str(runtime / 'ultima-runtime.obj')], "
                                       'check=True)\n'
                                       "            subprocess.run([CLANG, '-std=gnu2x', '-I' + str(ROOT / "
                                       "'include'),\n"
                                       "                            '-DULTIMA_PORTABLE_TOOLCHAIN=1',\n"
                                       '                            '
                                       '\'-DULTIMA_COMPILER_PATH="/missing-build-machine/Ultima"\',\n'
                                       '                            '
                                       '\'-DULTIMA_CLANG_PATH="/missing-build-machine/clang"\',\n'
                                       '                            '
                                       '\'-DULTIMA_RUNTIME_PATH="/missing-build-machine/runtime.c"\',\n'
                                       '                            '
                                       '\'-DULTIMA_RUNTIME_OBJECT_PATH="/missing-build-machine/runtime.obj"\',\n'
                                       '                            *(str(ROOT / p) for p in '
                                       "('src/driver/driver_build.c',\n"
                                       "                              'src/common/compiler_arena.c', "
                                       "'src/driver/compiler_object_cache.c',\n"
                                       "                              'src/driver/compiler_pdb.c')), '-ldl', "
                                       "'-o', str(bin_dir / 'UltimaBuild')], check=True)\n"
                                       '            # A controlled compiler stand-in emits real native '
                                       'objects. The\n'
                                       '            # builder and its runtime and linker selection are real '
                                       'code.\n'
                                       "            worker = bin_dir / 'Ultima'\n"
                                       "            worker.write_text('#!' + sys.executable + '\\nimport "
                                       "sys, subprocess\\n'\n"
                                       "                              'from pathlib import Path\\n'\n"
                                       "                              'a=sys.argv[1:]\\n'\n"
                                       '                              \'source=a[a.index("-o")-1]; '
                                       'out=a[a.index("-o")+1]\\n\'\n'
                                       '                              '
                                       '\'sys.exit(subprocess.call([str(Path(__file__).parent/"clang"),\'\n'
                                       '                              \' "-x", "c", "-c", source, "-o", '
                                       "out]))\\n')\n"
                                       '            worker.chmod(0o755)\n'
                                       "            (bin_dir / 'clang').symlink_to(CLANG)\n"
                                       "            moved = work / 'relocated distribution'\n"
                                       '            install.rename(moved)\n'
                                       "            project = work / 'unrelated project'\n"
                                       '            project.mkdir()\n'
                                       "            (project / 'main.ult').write_text('int main(void) { "
                                       "return 17; }\\n')\n"
                                       "            driver = moved / 'bin/UltimaBuild'\n"
                                       "            env = dict(os.environ, PATH='/usr/bin:/bin')\n"
                                       '\n'
                                       '            def build(*extra, success=True):\n'
                                       "                p = subprocess.run([str(driver), *extra, '-o', "
                                       "'game', 'main.ult'],\n"
                                       '                                   cwd=project, env=env, '
                                       'capture_output=True, text=True, timeout=60)\n'
                                       '                self.assertEqual(p.returncode == 0, success, '
                                       'p.stdout + p.stderr)\n'
                                       '                return p\n'
                                       '\n'
                                       '            build()\n'
                                       '            self.assertEqual(subprocess.run([str(project / '
                                       "'game')]).returncode, 17)\n"
                                       "            build('--runtime-source')\n"
                                       '            self.assertEqual(subprocess.run([str(project / '
                                       "'game')]).returncode, 17)\n"
                                       "            build('--compiler', str(moved / 'bin/Ultima'))\n"
                                       "            previous = (project / 'game').read_bytes()\n"
                                       "            obj = moved / 'lib/ultima/ultima-runtime.obj'\n"
                                       '            obj.unlink()\n'
                                       "            self.assertIn('Cannot open runtime', "
                                       'build(success=False).stderr)\n'
                                       "            self.assertEqual((project / 'game').read_bytes(), "
                                       'previous)\n'
                                       "            build('--runtime-source')\n"
                                       '            self.assertEqual(subprocess.run([str(project / '
                                       "'game')]).returncode, 17)\n"
                                       '\n'
                                       '\n'
                                       "if __name__ == '__main__':\n"
                                       '    unittest.main()\n')),
 'tools/build_compiler_release.py': ('created',
                                     (('f11336e96a23c2e9ad3918c20c5ddca162b47da7bf1c6e5ea41c0a207cd26eec',),
                                      '#!/usr/bin/env python3\n'
                                      '"""Build and smoke-test a native compiler archive using an explicit '
                                      'LLVM SDK."""\n'
                                      'import argparse\n'
                                      'import hashlib\n'
                                      'import os\n'
                                      'from pathlib import Path\n'
                                      'import shutil\n'
                                      'import subprocess\n'
                                      'import sys\n'
                                      '\n'
                                      'import package_compiler\n'
                                      '\n'
                                      'ROOT = Path(__file__).resolve().parents[1]\n'
                                      "LLVM_VERSION = '23.1.4'\n"
                                      '# Official LLVM release development archives (not the Windows '
                                      'installer).\n'
                                      '# '
                                      'https://github.com/llvm/llvm-project/releases/expanded_assets/llvmorg-23.1.4\n'
                                      'LLVM_ARCHIVES = {\n'
                                      "    'windows-x64': "
                                      "('clang+llvm-23.1.4-x86_64-pc-windows-msvc.tar.xz',\n"
                                      '                    '
                                      "'854bffcfc84528e0ee92490ff5c178920abd358a79c3e98f053e41e3e8e4c6d2'),\n"
                                      "    'linux-x64': ('LLVM-23.1.4-Linux-X64.tar.xz',\n"
                                      '                  '
                                      "'25d814fda50d5fb0084b42be09605d8b1595d49d5e2e03a3345d7e112ff6f9f3'),\n"
                                      "    'macos-arm64': ('LLVM-23.1.4-macOS-ARM64.tar.xz',\n"
                                      '                    '
                                      "'5d3179db39adeca5b17a34d82708fe976bc60e055b05fe557878fb3fb64d39ef'),\n"
                                      '}\n'
                                      '\n'
                                      '\n'
                                      'def run(*args, env=None):\n'
                                      '    command = list(map(str, args))\n'
                                      "    print('+', repr(command), flush=True)\n"
                                      '    subprocess.run(command, cwd=ROOT, env=env, check=True)\n'
                                      '\n'
                                      '\n'
                                      'def check_digest(path, expected):\n'
                                      "    with path.open('rb') as stream:\n"
                                      "        actual = hashlib.file_digest(stream, 'sha256').hexdigest()\n"
                                      '    if actual != expected:\n'
                                      "        raise ValueError(f'LLVM archive SHA-256 mismatch: "
                                      "{path.name}: {actual}')\n"
                                      '\n'
                                      '\n'
                                      'def llvm_config(prefix):\n'
                                      "    configs = [prefix / directory / 'cmake/llvm/LLVMConfig.cmake'\n"
                                      "               for directory in ('lib', 'lib64')]\n"
                                      '    found = [path for path in configs if path.is_file()]\n'
                                      '    if len(found) != 1:\n'
                                      "        raise ValueError(f'Expected exactly one LLVM development "
                                      "CMake package under {prefix}')\n"
                                      '    return found[0]\n'
                                      '\n'
                                      '\n'
                                      'def find_llvm(extracted):\n'
                                      '    # Accept a flat archive or a single enclosing release directory. '
                                      'Do not\n'
                                      '    # search the host PATH or pick an arbitrary installation from the '
                                      'disk.\n'
                                      '    candidates = []\n'
                                      '    for prefix in [extracted, *sorted(p for p in extracted.iterdir() '
                                      'if p.is_dir())]:\n'
                                      '        if any((prefix / directory / '
                                      "'cmake/llvm/LLVMConfig.cmake').is_file()\n"
                                      "               for directory in ('lib', 'lib64')):\n"
                                      '            llvm_config(prefix)\n'
                                      '            candidates.append(prefix)\n'
                                      '    if len(candidates) != 1:\n'
                                      "        raise ValueError(f'Expected one LLVM development archive in "
                                      "{extracted}, found {len(candidates)}')\n"
                                      '    return candidates[0].resolve()\n'
                                      '\n'
                                      '\n'
                                      'def provision(target, work):\n'
                                      '    name, digest = LLVM_ARCHIVES[target]\n'
                                      '    archive = work / name\n'
                                      '    url = '
                                      "f'https://github.com/llvm/llvm-project/releases/download/llvmorg-{LLVM_VERSION}/{name}'\n"
                                      "    run('curl', '--fail', '--location', '--retry', '3', '--proto', "
                                      "'=https',\n"
                                      "        '--proto-redir', '=https', '--output', archive, url)\n"
                                      '    # Never unpack bytes that differ from the reviewed upstream '
                                      'release.\n'
                                      '    check_digest(archive, digest)\n'
                                      "    extracted = work / 'llvm-sdk'\n"
                                      '    extracted.mkdir()\n'
                                      "    run('tar', '-xf', archive, '-C', extracted)\n"
                                      '    archive.unlink()\n'
                                      '    return find_llvm(extracted)\n'
                                      '\n'
                                      '\n'
                                      'def license_files(prefix):\n'
                                      '    # Keep the upstream license and any notices supplied with its '
                                      'distribution.\n'
                                      '    # Do not synthesize a license or silently fall back to a host '
                                      'LLVM install.\n'
                                      '    candidates = list(prefix.iterdir())\n'
                                      "    share = prefix / 'share'\n"
                                      '    if share.is_dir():\n'
                                      "        candidates.extend(share.rglob('*'))\n"
                                      '    notices = sorted({p for p in candidates if p.is_file() and '
                                      'p.stat().st_size\n'
                                      "                      and p.name.lower().startswith(('license', "
                                      "'licence', 'copying', 'notice'))})\n"
                                      "    if not any('Apache License' in p.read_text(encoding='utf-8', "
                                      "errors='replace')\n"
                                      "               and 'LLVM' in p.read_text(encoding='utf-8', "
                                      "errors='replace')\n"
                                      '               for p in notices):\n'
                                      "        raise ValueError(f'No LLVM redistribution license found in "
                                      "{prefix}; supply an explicit --license')\n"
                                      '    return notices\n'
                                      '\n'
                                      '\n'
                                      'def require_sdk(prefix):\n'
                                      '    config = llvm_config(prefix)\n'
                                      '    suffix = package_compiler.SUFFIX\n'
                                      "    clang = prefix / 'bin' / ('clang' + suffix)\n"
                                      "    linker = prefix / 'bin' / package_compiler.LINKER\n"
                                      "    required = [clang, linker, prefix / 'include/llvm-c/Core.h']\n"
                                      "    if os.name == 'nt':\n"
                                      "        required.append(prefix / 'bin/llvm-objdump.exe')\n"
                                      '    for path in required:\n'
                                      '        if not path.is_file():\n'
                                      "            raise ValueError(f'Missing LLVM development SDK "
                                      "component: {path}')\n"
                                      '    return config, clang\n'
                                      '\n'
                                      '\n'
                                      'def build_release(target, version, work, llvm_root=None, '
                                      'licenses=()):\n'
                                      '    if target != package_compiler.native_target():\n'
                                      "        raise ValueError(f'Requested {target}, running on "
                                      "{package_compiler.native_target()}')\n"
                                      '    expected = package_compiler.archive_name(version)\n'
                                      '    if llvm_root is None and target not in LLVM_ARCHIVES:\n'
                                      "        raise ValueError(f'No pinned LLVM development archive for "
                                      "{target}')\n"
                                      '    if work.exists() or work.is_symlink():\n'
                                      "        raise ValueError(f'Work directory must not exist: {work}')\n"
                                      '    work = work.absolute()\n'
                                      '    work.mkdir(parents=True)\n'
                                      '    prefix = Path(llvm_root).resolve() if llvm_root else '
                                      'provision(target, work)\n'
                                      '    config, clang = require_sdk(prefix)\n'
                                      '    notices = [p.resolve() for p in licenses] if licenses else '
                                      'license_files(prefix)\n'
                                      '    if any(not p.is_file() or not p.stat().st_size for p in '
                                      'notices):\n'
                                      "        raise ValueError('Missing or empty redistribution notice')\n"
                                      "    build, stage, bundle, dist = (work / name for name in ('build', "
                                      "'stage', 'bundle', 'dist'))\n"
                                      '    env = os.environ.copy()\n'
                                      '    # Preserve SDK variables, not a build-machine override of the '
                                      'linker or\n'
                                      '    # compiler. Put the selected LLVM tools first for the build and '
                                      'scanner.\n'
                                      '    for key in list(env):\n'
                                      "        if key.upper().startswith(('ULTIMA_', 'DYLD_')) or "
                                      'key.upper() in (\n'
                                      "                'LD_LIBRARY_PATH', 'LD_PRELOAD', 'LD_AUDIT', 'CC', "
                                      "'CXX', 'CFLAGS', 'CXXFLAGS', 'LDFLAGS'):\n"
                                      '            del env[key]\n'
                                      "    env['PATH'] = str(clang.parent) + os.pathsep + env.get('PATH', "
                                      "'')\n"
                                      "    if sys.platform == 'darwin' and not env.get('SDKROOT'):\n"
                                      "        env['SDKROOT'] = subprocess.check_output(['xcrun', '--sdk', "
                                      "'macosx', '--show-sdk-path'], text=True).strip()\n"
                                      "    run('cmake', '--version', env=env)\n"
                                      "    run(clang, '--version', env=env)\n"
                                      "    run('cmake', '-S', ROOT, '-B', build, '-G', 'Ninja',\n"
                                      "        '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_TESTING=OFF',\n"
                                      "        '-DULTIMA_PORTABLE_TOOLCHAIN=ON', '-DCMAKE_C_COMPILER=' + "
                                      'clang.as_posix(),\n'
                                      "        '-DLLVM_DIR=' + config.parent.as_posix(),\n"
                                      "        '-DULTIMA_DISTRIBUTION_CLANG=' + clang.as_posix(), env=env)\n"
                                      "    run('cmake', '--build', build, '--config', 'Release', '--target', "
                                      "'Ultima', 'UltimaBuild', env=env)\n"
                                      "    run('cmake', '--install', build, '--config', 'Release', "
                                      "'--prefix', stage,\n"
                                      "        '--component', 'UltimaToolchain', env=env)\n"
                                      '    # Confirm the metadata points at the selected SDK, not a globally '
                                      'installed\n'
                                      '    # LLVM package of a different version. The bundler checks '
                                      'matching majors.\n'
                                      '    metadata = (build / '
                                      "'ultima-distribution-Release.txt').read_text(encoding='utf-8').splitlines()\n"
                                      '    if len(metadata) != 6 or not '
                                      'Path(metadata[3]).resolve().is_relative_to(prefix):\n'
                                      "        raise ValueError('Configured LLVM shared library escaped the "
                                      "selected SDK')\n"
                                      '    if llvm_root is None and metadata[5] != LLVM_VERSION:\n'
                                      "        raise ValueError(f'Expected pinned LLVM {LLVM_VERSION}, got "
                                      "{metadata[5]}')\n"
                                      "    notice_args = [arg for p in notices for arg in ('--license', p)]\n"
                                      '    run(sys.executable, ROOT / '
                                      "'tools/bundle_compiler_dependencies.py',\n"
                                      "        '--build', build, '--config', 'Release', '--stage', stage,\n"
                                      "        '--output', bundle, *notice_args, env=env)\n"
                                      "    # Do not expose the downloaded LLVM's bin directory to the "
                                      'extracted smoke\n'
                                      '    # tests; keep the original host SDK environment needed for native '
                                      'linking.\n'
                                      '    smoke_env = env.copy()\n'
                                      "    smoke_env['PATH'] = os.environ.get('PATH', '')\n"
                                      "    run(sys.executable, ROOT / 'tools/package_compiler.py', "
                                      "'--bundle', bundle,\n"
                                      "        '--output-dir', dist, '--version', version, env=smoke_env)\n"
                                      '    archive = dist / expected\n'
                                      '    if not archive.is_file() or not archive.stat().st_size or '
                                      'set(dist.iterdir()) != {archive}:\n'
                                      "        raise ValueError(f'Packaging did not produce exactly "
                                      "{expected}')\n"
                                      "    print(f'Verified compiler archive: {archive}', flush=True)\n"
                                      '    return archive\n'
                                      '\n'
                                      '\n'
                                      'def main():\n'
                                      '    parser = argparse.ArgumentParser(description=__doc__)\n'
                                      "    parser.add_argument('--target', "
                                      'default=package_compiler.native_target())\n'
                                      "    parser.add_argument('--version', required=True)\n"
                                      "    parser.add_argument('--work', required=True, type=Path)\n"
                                      "    parser.add_argument('--llvm-root', type=Path, help='Use an "
                                      "existing native LLVM development SDK instead of downloading')\n"
                                      "    parser.add_argument('--license', action='append', type=Path, "
                                      "default=[], help='Explicit redistribution notice (repeatable)')\n"
                                      '    args = parser.parse_args()\n'
                                      '    try:\n'
                                      '        build_release(args.target, args.version, args.work, '
                                      'args.llvm_root, args.license)\n'
                                      '    except (OSError, ValueError, subprocess.SubprocessError) as exc:\n'
                                      "        parser.exit(1, f'Compiler release build failed: {exc}\\n')\n"
                                      '\n'
                                      '\n'
                                      "if __name__ == '__main__':\n"
                                      '    main()\n')),
 'tools/bundle_compiler_dependencies.py': ('created',
                                           (('cc2a1f02f772abd6b71efdcea04a88118166f78f992ac972c6e7e50bf78e74cf',),
                                            '#!/usr/bin/env python3\n'
                                            '"""Bundle a native LLVM toolchain into a new, relocatable '
                                            'Ultima installation."""\n'
                                            'import argparse\n'
                                            'import hashlib\n'
                                            'import os\n'
                                            'from pathlib import Path\n'
                                            'import re\n'
                                            'import shutil\n'
                                            'import subprocess\n'
                                            'import sys\n'
                                            'import tempfile\n'
                                            '\n'
                                            'ROOT = Path(__file__).resolve().parents[1]\n'
                                            "WINDOWS = os.name == 'nt'\n"
                                            "MAC = sys.platform == 'darwin'\n"
                                            "SUFFIX = '.exe' if WINDOWS else ''\n"
                                            '\n'
                                            '\n'
                                            'def run(*args):\n'
                                            '    result = subprocess.run([str(a) for a in args], text=True, '
                                            "encoding='utf-8',\n"
                                            "                            errors='replace', "
                                            'capture_output=True, timeout=180)\n'
                                            '    if result.returncode:\n'
                                            "        raise ValueError(f'{args[0]} failed "
                                            "({result.returncode}):\\n{result.stdout}{result.stderr}')\n"
                                            '    return result.stdout.strip()\n'
                                            '\n'
                                            '\n'
                                            'def tool(name):\n'
                                            '    path = shutil.which(name)\n'
                                            '    if not path:\n'
                                            "        raise ValueError(f'Required tool not found: {name}')\n"
                                            '    return path\n'
                                            '\n'
                                            '\n'
                                            'def inside(path, root):\n'
                                            '    return path.resolve().is_relative_to(root.resolve())\n'
                                            '\n'
                                            '\n'
                                            'def llvm_name(name):\n'
                                            '    return '
                                            "bool(re.match(r'(?i)^(?:lib)?(?:llvm|clang|lto)(?:[-.0-9_]|$)', "
                                            'name))\n'
                                            '\n'
                                            '\n'
                                            'def system_library(path):\n'
                                            '    if llvm_name(path.name) or llvm_name(path.resolve().name):\n'
                                            '        return False\n'
                                            '    if WINDOWS:\n'
                                            "        return inside(path, Path(os.environ.get('SystemRoot', "
                                            "r'C:\\Windows')))\n"
                                            '    if MAC:\n'
                                            "        return any(inside(path, Path(p)) for p in ('/usr/lib', "
                                            "'/System/Library'))\n"
                                            '    # Distro-owned system libraries remain host prerequisites. '
                                            'A dedicated\n'
                                            '    # LLVM directory underneath /usr/lib is different from the '
                                            'system libdir.\n'
                                            "    if any(re.fullmatch(r'llvm(?:-[0-9.]+)?', part) for part in "
                                            'path.resolve().parts):\n'
                                            '        return False\n'
                                            "    return any(inside(path, Path(p)) for p in ('/lib', "
                                            "'/lib64', '/usr/lib', '/usr/lib64'))\n"
                                            '\n'
                                            '\n'
                                            'def quote_cmake(path):\n'
                                            '    value = Path(path).as_posix()\n'
                                            '    # CMake list separators and newlines are not portable '
                                            'installation paths.\n'
                                            "    if any(c in value for c in ';\\n\\r') or ']==]' in value:\n"
                                            "        raise ValueError(f'Unsupported path for dependency "
                                            "scanner: {value}')\n"
                                            "    return '[==[' + value + ']==]'\n"
                                            '\n'
                                            '\n'
                                            'def scan(executables, libraries, directories=(), '
                                            'objdump=None):\n'
                                            "    with tempfile.TemporaryDirectory(prefix='ultima dependency "
                                            "scan ') as temp:\n"
                                            "        src = Path(temp) / 'input.cmake'\n"
                                            "        out = Path(temp) / 'dependencies.txt'\n"
                                            "        text = ''\n"
                                            "        for name, paths in [('executables', executables), "
                                            "('libraries', libraries),\n"
                                            "                            ('directories', directories), "
                                            "('objdump', [objdump] if objdump else [])]:\n"
                                            "            text += f'set(scan_{name} ' + ' "
                                            "'.join(map(quote_cmake, paths)) + ')\\n'\n"
                                            "        src.write_text(text, encoding='utf-8')\n"
                                            "        run(tool('cmake'), '-Dscan_input=' + str(src), "
                                            "'-Dscan_output=' + str(out),\n"
                                            "            '-P', ROOT / "
                                            "'cmake/ScanCompilerDependencies.cmake')\n"
                                            '        return [Path(line) for line in '
                                            "out.read_text(encoding='utf-8').splitlines() if line]\n"
                                            '\n'
                                            '\n'
                                            'def copy_file(src, dest):\n'
                                            '    if dest.exists():\n'
                                            '        # Do not silently replace colliding SONAMEs or '
                                            'toolchain components.\n'
                                            "        with src.open('rb') as a, dest.open('rb') as b:\n"
                                            "            if hashlib.file_digest(a, 'sha256').digest() != "
                                            "hashlib.file_digest(b, 'sha256').digest():\n"
                                            "                raise ValueError(f'Conflicting bundle file: "
                                            "{dest.name}')\n"
                                            '        return\n'
                                            '    shutil.copy2(src, dest)\n'
                                            '\n'
                                            '\n'
                                            'def elf_relocate(path, packaged, library):\n'
                                            "    info = run(tool('readelf'), '-d', path)\n"
                                            "    needed = re.findall(r'\\(NEEDED\\).*?\\[([^\\]]+)\\]', "
                                            'info)\n'
                                            "    if any('/' in name for name in needed):\n"
                                            "        raise ValueError(f'Absolute or path-qualified ELF "
                                            "dependency: {path}')\n"
                                            '    rpaths = '
                                            "re.findall(r'\\((?:RPATH|RUNPATH)\\).*?\\[([^\\]]*)\\]', info)\n"
                                            "    desired = '$ORIGIN' if library else '$ORIGIN/../lib'\n"
                                            '    # Either relative spelling resolves to lib/ when the binary '
                                            'is in lib/.\n'
                                            "    equivalent = {desired, '$ORIGIN/../lib'} if library else "
                                            '{desired}\n'
                                            '    entries = [entry for rpath in rpaths for entry in '
                                            "rpath.split(':')]\n"
                                            '    if (any(entry not in equivalent for entry in entries)\n'
                                            '            or (packaged.intersection(needed) and not '
                                            'entries)):\n'
                                            "        run(tool('patchelf'), '--set-rpath', desired, path)\n"
                                            '\n'
                                            '\n'
                                            'def mac_relocate(path, packaged, library):\n'
                                            '    args = []\n'
                                            '    own_id = None\n'
                                            '    if library:\n'
                                            "        ids = run(tool('otool'), '-D', path).splitlines()[1:]\n"
                                            '        if ids:\n'
                                            '            own_id = ids[0].strip()\n'
                                            "            args.extend(('-id', '@rpath/' + path.name))\n"
                                            "    for line in run(tool('otool'), '-L', path).splitlines():\n"
                                            "        match = re.match(r'\\s+(.+) \\(compatibility version ', "
                                            'line)\n'
                                            '        if not match:\n'
                                            '            continue\n'
                                            '        old = match.group(1)\n'
                                            "        if old == own_id or old.startswith(('/usr/lib/', "
                                            "'/System/Library/')):\n"
                                            '            continue\n'
                                            '        name = Path(old).name\n'
                                            '        if name not in packaged:\n'
                                            "            raise ValueError(f'Unbundled Mach-O dependency "
                                            "{old} in {path}')\n"
                                            "        new = ('@loader_path/' if library else "
                                            "'@loader_path/../lib/') + name\n"
                                            '        if old != new:\n'
                                            "            args.extend(('-change', old, new))\n"
                                            '    # Remove build-machine search paths. All non-system loads '
                                            'use loader_path.\n'
                                            "    info = run(tool('otool'), '-l', path)\n"
                                            "    for old in dict.fromkeys(re.findall(r'cmd "
                                            "LC_RPATH\\s+cmdsize \\d+\\s+path (.+?) \\(offset \\d+\\)', "
                                            'info)):\n'
                                            "        args.extend(('-delete_rpath', old))\n"
                                            '    if args:\n'
                                            "        run(tool('install_name_tool'), *args, path)\n"
                                            "        run(tool('codesign'), '--force', '--sign', '-', path)\n"
                                            '\n'
                                            '\n'
                                            'def metadata(build, config):\n'
                                            '    lines = (build / '
                                            "f'ultima-distribution-{config}.txt').read_text(encoding='utf-8').splitlines()\n"
                                            '    if len(lines) != 6:\n'
                                            "        raise ValueError('Invalid portable build metadata')\n"
                                            '    paths = [Path(x) for x in lines[:5]]\n'
                                            '    if any(not p.is_absolute() or not p.is_file() for p in '
                                            'paths[:4]) or not paths[4].is_absolute() or not '
                                            'paths[4].is_dir():\n'
                                            "        raise ValueError('Build Ultima and UltimaBuild before "
                                            "bundling; LLVM tools must exist')\n"
                                            '    return (*paths, lines[5])\n'
                                            '\n'
                                            '\n'
                                            'def bundle(build, config, stage, output, licenses, '
                                            'extra_roots=()):\n'
                                            '    if not (WINDOWS or MAC or '
                                            "sys.platform.startswith('linux')):\n"
                                            "        raise ValueError('Native Windows, Linux and macOS "
                                            "builds only')\n"
                                            '    build, stage, output = (p.absolute() for p in (build, '
                                            'stage, output))\n'
                                            '    if output.exists() or output.is_symlink() or inside(output, '
                                            'stage):\n'
                                            "        raise ValueError('Output must be a new directory "
                                            "outside the install stage')\n"
                                            '    if not re.fullmatch(r"[A-Za-z0-9_-]+", config):\n'
                                            '        raise ValueError("Invalid build configuration")\n'
                                            '    compiler, builder, clang, llvm, tools_dir, llvm_version = '
                                            'metadata(build, config)\n'
                                            '    # Use matching native Clang and LLD from the build '
                                            'toolchain, not PATH.\n'
                                            "    linker_name = ('lld-link.exe' if WINDOWS else 'ld64.lld' if "
                                            "MAC else 'ld.lld')\n"
                                            '    linker = clang.parent / linker_name\n'
                                            '    if not linker.is_file():\n'
                                            '        linker = tools_dir / linker_name\n'
                                            '    if not linker.is_file():\n'
                                            "        raise ValueError(f'Missing matching LLVM linker: "
                                            "{linker_name}')\n"
                                            '    # Matching majors are needed for bitcode and LTO '
                                            'interoperability.\n'
                                            "    major = llvm_version.split('.')[0]\n"
                                            "    clang_version = re.search(r'clang version (\\d+)', "
                                            "run(clang, '--version'))\n"
                                            "    linker_version = re.search(r'LLD (\\d+)', run(linker, "
                                            "'--version'))\n"
                                            '    if not major.isdigit() or not clang_version or not '
                                            'linker_version or any(\n'
                                            '            match.group(1) != major for match in '
                                            '(clang_version, linker_version)):\n'
                                            "        raise ValueError(f'Clang and LLD must match LLVM major "
                                            "version {major}')\n"
                                            "    resource = Path(run(clang, '-print-resource-dir'))\n"
                                            "    if not (resource / 'include/stddef.h').is_file():\n"
                                            "        raise ValueError(f'Missing Clang resource headers: "
                                            "{resource}')\n"
                                            '    if not licenses or any(not p.is_file() or p.stat().st_size '
                                            '== 0 for p in licenses):\n'
                                            "        raise ValueError('Supply the LLVM license and notices "
                                            "for redistributed dependencies')\n"
                                            "    for name in ('Ultima', 'UltimaBuild'):\n"
                                            "        if not (stage / 'bin' / (name + SUFFIX)).is_file():\n"
                                            "            raise ValueError('Install the UltimaToolchain CMake "
                                            "component first')\n"
                                            '    if not (stage / '
                                            "'lib/ultima/ultima-runtime.obj').is_file():\n"
                                            "        raise ValueError('Missing installed runtime object')\n"
                                            "    if any(p.is_symlink() for p in stage.rglob('*')):\n"
                                            "        raise ValueError('Install stage must not contain "
                                            "symlinks')\n"
                                            '    roots = [clang.resolve().parent.parent, '
                                            'tools_dir.resolve().parent,\n'
                                            '             llvm.resolve().parent, *[p.resolve() for p in '
                                            'extra_roots]]\n'
                                            '    # Search paths are only for scanning the original binaries. '
                                            'No fallback\n'
                                            '    # search directories are supplied for the relocated '
                                            'installation.\n'
                                            '    directories = list(dict.fromkeys([clang.parent, tools_dir, '
                                            'llvm.parent,\n'
                                            "                                     *[r / 'bin' for r in "
                                            'extra_roots],\n'
                                            "                                     *[r / 'lib' for r in "
                                            'extra_roots], *extra_roots]))\n'
                                            "    objdump = tools_dir / 'llvm-objdump.exe' if WINDOWS else "
                                            'None\n'
                                            '    if objdump and not objdump.is_file():\n'
                                            '        objdump = None  # CMake can use native dumpbin '
                                            'instead.\n'
                                            '    dependencies = scan([compiler, builder, clang, linker], '
                                            '[llvm], directories, objdump)\n'
                                            '    selected = {llvm, *[p for p in dependencies if not '
                                            'system_library(p)]}\n'
                                            '    # Windows development builds place a copy of LLVM-C.dll '
                                            'beside Ultima.\n'
                                            '    # Accept that copy only if its bytes agree with the '
                                            'selected LLVM target.\n'
                                            '    for candidate in list(selected):\n'
                                            '        if (candidate.resolve() != llvm.resolve() and '
                                            'candidate.name.casefold() == llvm.name.casefold()\n'
                                            '                and candidate.parent.resolve() in '
                                            '{compiler.parent.resolve(), builder.parent.resolve()}):\n'
                                            "            with candidate.open('rb') as a, llvm.open('rb') as "
                                            'b:\n'
                                            "                if hashlib.file_digest(a, 'sha256').digest() != "
                                            "hashlib.file_digest(b, 'sha256').digest():\n"
                                            "                    raise ValueError(f'Build-tree LLVM copy "
                                            "differs from configured library: {candidate}')\n"
                                            '            selected.remove(candidate)\n'
                                            '    for p in selected:\n'
                                            '        if not any(inside(p, root) for root in roots):\n'
                                            "            raise ValueError(f'Unapproved redistributable "
                                            "library: {p}; supply --extra-root and its license')\n"
                                            '    output.parent.mkdir(parents=True, exist_ok=True)\n'
                                            "    with tempfile.TemporaryDirectory(prefix='ultima bundle ', "
                                            'dir=output.parent) as temp:\n'
                                            "        dest = Path(temp) / 'relocated installation'\n"
                                            '        shutil.copytree(stage, dest)\n'
                                            "        bin_dir, lib_dir = dest / 'bin', dest / 'lib'\n"
                                            '        library_dir = bin_dir if WINDOWS else lib_dir\n'
                                            "        copy_file(clang, bin_dir / ('clang' + SUFFIX))\n"
                                            '        copy_file(linker, bin_dir / linker_name)\n'
                                            "        resource_dest = lib_dir / 'clang' / resource.name\n"
                                            '        shutil.copytree(resource, resource_dest)\n'
                                            '        names = set()\n'
                                            '        for src in sorted(selected):\n'
                                            '            # Materialize loader aliases as files so ZIP '
                                            'extraction also works.\n'
                                            '            for name in {src.name, src.resolve().name}:\n'
                                            '                copy_file(src, library_dir / name)\n'
                                            '                names.add(name)\n'
                                            '        executables = [bin_dir / (n + SUFFIX) for n in '
                                            "('Ultima', 'UltimaBuild', 'clang')]\n"
                                            '        executables.append(bin_dir / linker_name)\n'
                                            '        libraries = [library_dir / n for n in sorted(names)]\n'
                                            '        if not WINDOWS:\n'
                                            '            relocate = mac_relocate if MAC else elf_relocate\n'
                                            '            for p in executables:\n'
                                            '                relocate(p, names, False)\n'
                                            '            for p in libraries:\n'
                                            '                relocate(p, names, True)\n'
                                            '        # Reject build-host LLVM fallback, even when it happens '
                                            'to be installed.\n'
                                            '        for dep in scan(executables, libraries, '
                                            'objdump=objdump):\n'
                                            '            if not inside(dep, dest) and (dep.name.casefold() '
                                            'in {n.casefold() for n in names} or not system_library(dep)):\n'
                                            "                raise ValueError(f'Relocated bundle resolves "
                                            "external dependency: {dep}')\n"
                                            '        staged_clang = executables[2]\n'
                                            '        if Path(run(staged_clang, '
                                            "'-print-resource-dir')).resolve() != resource_dest.resolve():\n"
                                            "            raise ValueError('Clang did not select the bundled "
                                            "resource directory')\n"
                                            "        run(staged_clang, '--version')\n"
                                            "        run(executables[-1], '--version')\n"
                                            "        notice_dir = dest / 'share/licenses/llvm'\n"
                                            '        notice_dir.mkdir(parents=True)\n'
                                            '        for index, license_path in enumerate(licenses):\n'
                                            '            copy_file(license_path, notice_dir / '
                                            "f'{index+1}-{license_path.name}')\n"
                                            '        if output.exists():\n'
                                            "            raise ValueError('Output already exists')\n"
                                            '        dest.rename(output)\n'
                                            '    return output\n'
                                            '\n'
                                            '\n'
                                            'def main():\n'
                                            '    p = argparse.ArgumentParser(description=__doc__)\n'
                                            "    p.add_argument('--build', required=True, type=Path)\n"
                                            "    p.add_argument('--config', default='Release')\n"
                                            "    p.add_argument('--stage', required=True, type=Path)\n"
                                            "    p.add_argument('--output', required=True, type=Path)\n"
                                            "    p.add_argument('--license', required=True, action='append', "
                                            'type=Path,\n'
                                            "                   help='LLVM license or additional "
                                            "redistributed dependency notice (repeatable)')\n"
                                            "    p.add_argument('--extra-root', action='append', default=[], "
                                            'type=Path,\n'
                                            "                   help='Approved additional native library "
                                            "directory or toolchain prefix')\n"
                                            '    a = p.parse_args()\n'
                                            '    try:\n'
                                            '        print(bundle(a.build, a.config, a.stage, a.output, '
                                            'a.license, a.extra_root))\n'
                                            '    except (OSError, ValueError, subprocess.SubprocessError) as '
                                            'exc:\n'
                                            "        p.exit(1, f'Bundle failed: {exc}\\n')\n"
                                            '\n'
                                            '\n'
                                            "if __name__ == '__main__':\n"
                                            '    main()\n')),
 'tools/package_compiler.py': ('created',
                               (('8d2f86b109daf878f1ad3f8015c16c67e38198f96bda060f873989b5bc2aee0c',),
                                '#!/usr/bin/env python3\n'
                                '"""Create and smoke-test a native Ultima release archive before publishing '
                                'it."""\n'
                                'import argparse\n'
                                'import gzip\n'
                                'import hashlib\n'
                                'import os\n'
                                'from pathlib import Path\n'
                                'import platform\n'
                                'import re\n'
                                'import shutil\n'
                                'import stat\n'
                                'import subprocess\n'
                                'import sys\n'
                                'import tarfile\n'
                                'import tempfile\n'
                                'import zipfile\n'
                                '\n'
                                '\n'
                                "SUFFIX = '.exe' if os.name == 'nt' else ''\n"
                                "LINKER = 'lld-link.exe' if os.name == 'nt' else 'ld64.lld' if sys.platform "
                                "== 'darwin' else 'ld.lld'\n"
                                '\n'
                                '\n'
                                'def native_target():\n'
                                "    system = {'Windows': 'windows', 'Linux': 'linux', 'Darwin': "
                                "'macos'}.get(platform.system())\n"
                                "    arch = {'amd64': 'x64', 'x86_64': 'x64', 'arm64': 'arm64', 'aarch64': "
                                "'arm64'}.get(platform.machine().lower())\n"
                                '    if not system or not arch:\n'
                                "        raise ValueError('Unsupported native release platform')\n"
                                "    return f'{system}-{arch}'\n"
                                '\n'
                                '\n'
                                'def archive_name(version):\n'
                                '    if not '
                                "re.fullmatch(r'(?:0|[1-9][0-9]*)\\.(?:0|[1-9][0-9]*)\\.(?:0|[1-9][0-9]*)(?:-[A-Za-z0-9]+(?:[.-][A-Za-z0-9]+)*)?', "
                                'version):\n'
                                "        raise ValueError('Expected version such as 0.1.0 or 0.1.0-rc.1 "
                                "(without v)')\n"
                                "    return f'ultima-{version}-{native_target()}' + ('.zip' if os.name == "
                                "'nt' else '.tar.gz')\n"
                                '\n'
                                '\n'
                                'def portable_name(name):\n'
                                "    for part in name.split('/'):\n"
                                "        if (not part or part in ('.', '..') or part.endswith(('.', ' '))\n"
                                '                or any(c in \'<>:"\\\\|?*\' or ord(c) < 32 for c in part)\n'
                                "                or re.fullmatch(r'(?i)CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9]', "
                                "part.split('.')[0])):\n"
                                "            raise ValueError(f'Nonportable archive path: {name}')\n"
                                '\n'
                                '\n'
                                'def file_hash(path):\n'
                                "    with path.open('rb') as stream:\n"
                                "        return hashlib.file_digest(stream, 'sha256').hexdigest()\n"
                                '\n'
                                '\n'
                                'def inventory(root):\n'
                                '    if root.is_symlink() or not root.is_dir():\n'
                                "        raise ValueError('Expected a regular bundle directory')\n"
                                '    files, seen = {}, set()\n'
                                "    for path in sorted(root.rglob('*')):\n"
                                '        name = path.relative_to(root).as_posix()\n'
                                '        portable_name(name)\n'
                                '        info = path.lstat()\n'
                                '        if name.casefold() in seen:\n'
                                "            raise ValueError(f'Case-insensitive path collision: {name}')\n"
                                '        seen.add(name.casefold())\n'
                                '        if stat.S_ISLNK(info.st_mode) or getattr(info, '
                                "'st_file_attributes', 0) & 0x400:\n"
                                "            raise ValueError(f'Symlink or reparse point: {name}')\n"
                                '        if stat.S_ISDIR(info.st_mode):\n'
                                '            continue\n'
                                '        if not stat.S_ISREG(info.st_mode):\n'
                                "            raise ValueError(f'Not a regular file: {name}')\n"
                                '        mode = 0o755 if info.st_mode & 0o111 else 0o644\n'
                                '        files[name] = (info.st_size, file_hash(path), mode)\n'
                                '    return files\n'
                                '\n'
                                '\n'
                                'def require_bundle(files):\n'
                                "    required = ['LICENSE', 'lib/ultima/ultima-runtime.obj', "
                                "'lib/ultima/src/runtime.c',\n"
                                "                'lib/ultima/include/ultima_base.h', "
                                "'lib/ultima/include/cpu_features.h',\n"
                                "                'lib/ultima/lib/math.hult', "
                                "'lib/ultima/lib/vector_math.hult',\n"
                                "                'share/doc/ultima/compiler-installation.md', "
                                "'share/doc/ultima/hello.ult',\n"
                                "                'bin/' + LINKER]\n"
                                "    required += ['bin/' + name + SUFFIX for name in ('Ultima', "
                                "'UltimaBuild', 'clang')]\n"
                                '    for name in required:\n'
                                '        if name not in files or not files[name][0]:\n'
                                "            raise ValueError(f'Missing or empty bundle file: {name}')\n"
                                "    if not any(re.fullmatch(r'lib/clang/[^/]+/include/stddef\\.h', n) and "
                                'v[0] for n,v in files.items()):\n'
                                "        raise ValueError('Missing Clang resource headers')\n"
                                "    lib_dir = 'bin/' if os.name == 'nt' else 'lib/'\n"
                                "    if not any(n.startswith(lib_dir) and '/' not in n[len(lib_dir):]\n"
                                "               and re.match(r'(?i)(?:lib)?llvm(?:[-.0-9_]|$)', "
                                'n[len(lib_dir):]) and v[0]\n'
                                '               for n,v in files.items()):\n'
                                "        raise ValueError('Missing LLVM shared library')\n"
                                "    if not any(n.startswith('share/licenses/llvm/') and v[0] for n,v in "
                                'files.items()):\n'
                                "        raise ValueError('Missing LLVM redistribution notices')\n"
                                "    if os.name != 'nt':\n"
                                '        for name in required:\n'
                                "            if name.startswith('bin/') and files[name][2] != 0o755:\n"
                                "                raise ValueError(f'Not executable: {name}')\n"
                                '\n'
                                '\n'
                                'def write_archive(bundle, path, files):\n'
                                '    # Explicit regular-file members only; never archive links or host '
                                'metadata.\n'
                                "    if path.suffix == '.zip':\n"
                                "        with zipfile.ZipFile(path, 'w', compression=zipfile.ZIP_DEFLATED, "
                                'compresslevel=6) as archive:\n'
                                '            for name, (size, _, mode) in files.items():\n'
                                "                info = zipfile.ZipInfo('ultima/' + name)\n"
                                '                info.create_system = 3\n'
                                '                info.external_attr = (stat.S_IFREG | mode) << 16\n'
                                '                info.compress_type = zipfile.ZIP_DEFLATED\n'
                                '                info.file_size = size\n'
                                "                with archive.open(info, 'w', force_zip64=size >= 2**31) as "
                                "dest, (bundle/name).open('rb') as src:\n"
                                '                    shutil.copyfileobj(src, dest)\n'
                                '    else:\n'
                                "        with path.open('wb') as raw, gzip.GzipFile(filename='', "
                                "fileobj=raw, mode='wb', mtime=0) as compressed:\n"
                                "            with tarfile.open(fileobj=compressed, mode='w', "
                                'format=tarfile.PAX_FORMAT) as archive:\n'
                                '                for name, (size, _, mode) in files.items():\n'
                                "                    info = tarfile.TarInfo('ultima/' + name)\n"
                                '                    info.size, info.mode = size, mode\n'
                                "                    with (bundle/name).open('rb') as src:\n"
                                '                        archive.addfile(info, src)\n'
                                '\n'
                                '\n'
                                'def extract_verified(path, dest, files):\n'
                                '    # Extract only the exact inventory we just archived, without '
                                'extractall.\n'
                                '    remaining = dict(files)\n'
                                '    dest.mkdir()\n'
                                '\n'
                                '    def extract(name, size, mode, src):\n'
                                "        if not name.startswith('ultima/') or name[7:] not in remaining:\n"
                                "            raise ValueError(f'Unexpected or duplicate archive member: "
                                "{name}')\n"
                                '        rel = name[7:]\n'
                                '        expected_size, digest, expected_mode = remaining.pop(rel)\n'
                                '        if size != expected_size or mode != expected_mode:\n'
                                "            raise ValueError(f'Archive metadata mismatch: {name}')\n"
                                '        target = dest / rel\n'
                                '        target.parent.mkdir(parents=True, exist_ok=True)\n'
                                "        with target.open('xb') as out:\n"
                                '            shutil.copyfileobj(src, out)\n'
                                '        if target.stat().st_size != size or file_hash(target) != digest:\n'
                                "            raise ValueError(f'Archive content mismatch: {name}')\n"
                                "        if os.name != 'nt':\n"
                                '            target.chmod(mode)\n'
                                '\n'
                                "    if path.suffix == '.zip':\n"
                                '        with zipfile.ZipFile(path) as archive:\n'
                                '            for item in archive.infolist():\n'
                                '                mode = item.external_attr >> 16\n'
                                '                if not stat.S_ISREG(mode):\n'
                                "                    raise ValueError('Archive contains a nonregular "
                                "member')\n"
                                '                with archive.open(item) as src:\n'
                                '                    extract(item.filename, item.file_size, '
                                'stat.S_IMODE(mode), src)\n'
                                '    else:\n'
                                "        with tarfile.open(path, 'r:gz') as archive:\n"
                                '            for item in archive:\n'
                                '                if not item.isfile():\n'
                                "                    raise ValueError('Archive contains a nonregular "
                                "member')\n"
                                '                with archive.extractfile(item) as src:\n'
                                '                    extract(item.name, item.size, item.mode, src)\n'
                                '    if remaining:\n'
                                "        raise ValueError('Archive is missing inventory files')\n"
                                '\n'
                                '\n'
                                'def clean_environment():\n'
                                '    # Retain native SDK variables (INCLUDE/LIB on Windows, SDKROOT on '
                                'macOS)\n'
                                '    # and PATH for OS tools, but remove compiler and dynamic-loader '
                                'overrides.\n'
                                "    excluded = {'LD_LIBRARY_PATH', 'LD_PRELOAD', 'LD_AUDIT', 'CPATH',\n"
                                "                'C_INCLUDE_PATH', 'CPLUS_INCLUDE_PATH', 'LIBRARY_PATH',\n"
                                "                'COMPILER_PATH', 'GCC_EXEC_PREFIX', "
                                "'CCC_OVERRIDE_OPTIONS'}\n"
                                '    return {k:v for k,v in os.environ.items() if k.upper() not in excluded\n'
                                "            and not k.upper().startswith(('ULTIMA_', 'DYLD_', "
                                "'CLANG_CONFIG_FILE_'))}\n"
                                '\n'
                                '\n'
                                'def run(cwd, env, *args, failure=False):\n'
                                '    result = subprocess.run([str(a) for a in args], cwd=cwd, env=env,\n'
                                "                            text=True, encoding='utf-8', errors='replace',\n"
                                '                            capture_output=True, timeout=180)\n'
                                '    if (result.returncode != 0) != failure or result.returncode < 0 or '
                                'result.returncode > 255:\n'
                                "        raise ValueError(f'Smoke command failed: {args!r} (exit "
                                "{result.returncode})\\n{result.stdout}\\n{result.stderr}')\n"
                                '    return result\n'
                                '\n'
                                '\n'
                                'def smoke(bundle, work):\n'
                                '    """Run actual production tools, with no inputs from the source '
                                'checkout."""\n'
                                '    work.mkdir()\n'
                                '    env = clean_environment()\n'
                                "    compiler, builder, clang = (bundle/'bin'/(n+SUFFIX) for n in "
                                "('Ultima','UltimaBuild','clang'))\n"
                                '    def command(*args, **kw):\n'
                                '        return run(work, env, *args, **kw)\n'
                                "    def program(name, expected='42'):\n"
                                '        path = work / (name + SUFFIX)\n'
                                '        if not path.is_file() or command(path).stdout.strip() != expected:\n'
                                "            raise ValueError(f'Incorrect smoke program output: {name}')\n"
                                '    resource = Path(command(clang, '
                                "'-print-resource-dir').stdout.strip()).resolve()\n"
                                "    if resource.parent != (bundle/'lib/clang').resolve() or not "
                                "(resource/'include/stddef.h').is_file():\n"
                                "        raise ValueError('Clang resource directory escaped the extracted "
                                "bundle')\n"
                                "    command(clang, '--version')\n"
                                "    command(bundle/'bin'/LINKER, '--version')\n"
                                '    # Exercise a real resource header and the native SDK/linker as well.\n'
                                "    (work/'native.c').write_text('#include <stddef.h>\\n#include "
                                '<stdio.h>\\nint main(void) { printf("42\\\\n"); return sizeof(size_t)==0; '
                                "}\\n', encoding='utf-8')\n"
                                "    command(clang, 'native.c', '-fuse-ld=lld', '-o', 'native'+SUFFIX)\n"
                                "    program('native')\n"
                                '    # Compile the exact sample shipped to users, not a duplicate fixture.\n'
                                "    shutil.copyfile(bundle/'share/doc/ultima/hello.ult', work/'hello.ult')\n"
                                "    command(compiler, '--check', 'hello.ult')\n"
                                "    command(compiler, 'hello.ult', '-o', 'hello'+SUFFIX)\n"
                                "    program('hello', 'Hello, world!')\n"
                                "    (work/'value.hult').write_text('i64 answer() { return 42; }\\n', "
                                "encoding='utf-8')\n"
                                "    (work/'main with spaces.ult').write_text('include "
                                '"value.hult";\\ni64 main() { print(answer()); return 0; }\\n\', '
                                "encoding='utf-8')\n"
                                "    (work/'invalid.ult').write_text('i64 main() { return "
                                "missing_release_symbol; }\\n', encoding='utf-8')\n"
                                "    command(compiler, '--check', 'main with spaces.ult')\n"
                                "    rejected = command(compiler, '--check', 'invalid.ult', failure=True)\n"
                                "    if rejected.returncode != 1 or 'unknown identifier: "
                                "missing_release_symbol' not in rejected.stdout + rejected.stderr:\n"
                                "        raise ValueError('Invalid source was not rejected with the expected "
                                "diagnostic')\n"
                                "    command(compiler, '-c', 'main with spaces.ult', '-o', 'single.obj', "
                                "'--depfile', 'single.d')\n"
                                "    if not (work/'single.obj').stat().st_size or 'value.hult' not in "
                                "(work/'single.d').read_text(encoding='utf-8'):\n"
                                "        raise ValueError('Object or header dependency was not emitted')\n"
                                "    for name, flags in [('direct', []), ('runtime-source', "
                                "['--runtime-source'])]:\n"
                                "        command(compiler, *flags, 'main with spaces.ult', '-o', "
                                'name+SUFFIX)\n'
                                '        program(name)\n'
                                "    (work/'shared.hult').write_text('u32 answer();\\n', encoding='utf-8')\n"
                                '    (work/\'answer.ult\').write_text(\'include "shared.hult";\\nu32 '
                                "answer() { return 42; }\\n', encoding='utf-8')\n"
                                '    (work/\'multi.ult\').write_text(\'include "shared.hult";\\ni64 main() { '
                                "print(answer()); return 0; }\\n', encoding='utf-8')\n"
                                "    command(builder, '-j', '2', '-o', 'multi'+SUFFIX, 'multi.ult', "
                                "'answer.ult')\n"
                                "    program('multi')\n"
                                "    shutil.copytree(bundle/'lib/ultima/lib', work/'lib')\n"
                                "    (work/'math.ult').write_text('include "
                                '"lib/vector_math.hult";\\ninclude "lib/vector_geometry.hult";\\ni64 main() '
                                "{ if (length(vec3(3, 4, 0)) != 5) return 1; print(42); return 0; }\\n', "
                                "encoding='utf-8')\n"
                                "    command(compiler, 'math.ult', '-o', 'math'+SUFFIX)\n"
                                "    program('math')\n"
                                '\n'
                                '\n'
                                'def package(bundle, output_dir, version):\n'
                                "    if bundle.is_symlink() or getattr(bundle.lstat(), 'st_file_attributes', "
                                '0) & 0x400:\n'
                                "        raise ValueError('Bundle must not be a link or reparse point')\n"
                                '    bundle, output_dir = bundle.resolve(), output_dir.resolve()\n'
                                '    if output_dir.is_relative_to(bundle):\n'
                                "        raise ValueError('Output directory must be outside the bundle')\n"
                                '    name = archive_name(version)\n'
                                '    output = output_dir/name\n'
                                '    if output.exists() or output.is_symlink():\n'
                                "        raise ValueError(f'Release archive already exists: {output}')\n"
                                '    files = inventory(bundle)\n'
                                '    require_bundle(files)\n'
                                '    output_dir.mkdir(parents=True, exist_ok=True)\n'
                                "    with tempfile.TemporaryDirectory(prefix='ultima archive ', "
                                'dir=output_dir) as temp:\n'
                                '        archive = Path(temp)/name\n'
                                '        write_archive(bundle, archive, files)\n'
                                '        # A different path, with spaces, outside the checkout/install '
                                'tree.\n'
                                "        with tempfile.TemporaryDirectory(prefix='ultima extracted ') as "
                                'relocated:\n'
                                "            extracted = Path(relocated)/'relocated installation'\n"
                                '            extract_verified(archive, extracted, files)\n'
                                "            smoke(extracted, Path(relocated)/'unrelated project')\n"
                                '            if inventory(bundle) != files:\n'
                                "                raise ValueError('Bundle changed during packaging')\n"
                                '        # Same-filesystem hard link publishes only the completed archive '
                                'and\n'
                                '        # never overwrites an existing output (including a concurrent '
                                'writer).\n'
                                '        os.link(archive, output)\n'
                                '    return output\n'
                                '\n'
                                '\n'
                                'def main():\n'
                                '    p = argparse.ArgumentParser(description=__doc__)\n'
                                "    p.add_argument('--bundle', required=True, type=Path)\n"
                                "    p.add_argument('--output-dir', required=True, type=Path)\n"
                                "    p.add_argument('--version', required=True)\n"
                                '    a = p.parse_args()\n'
                                '    try:\n'
                                '        print(package(a.bundle, a.output_dir, a.version))\n'
                                '    except (OSError, ValueError, subprocess.SubprocessError, '
                                'tarfile.TarError, zipfile.BadZipFile) as exc:\n'
                                "        p.exit(1, f'Packaging failed: {exc}\\n')\n"
                                '\n'
                                '\n'
                                "if __name__ == '__main__':\n"
                                '    main()\n')),
 'tools/publish_compiler_release.py': ('created',
                                       (('5ab07b0917a54c9845f28403667c6a4a37b3e8940c4e3f890b05476f8db5c901',),
                                        '#!/usr/bin/env python3\n'
                                        '"""Verify native build artifacts and publish a complete compiler '
                                        'release."""\n'
                                        'import argparse\n'
                                        'import hashlib\n'
                                        'import json\n'
                                        'from pathlib import Path\n'
                                        'import re\n'
                                        'import shutil\n'
                                        'import stat\n'
                                        'import subprocess\n'
                                        '\n'
                                        "TARGETS = {'windows-x64': '.zip', 'linux-x64': '.tar.gz', "
                                        "'macos-arm64': '.tar.gz'}\n"
                                        'VERSION = '
                                        "re.compile(r'(?:0|[1-9][0-9]*)\\.(?:0|[1-9][0-9]*)\\.(?:0|[1-9][0-9]*)(?:-[A-Za-z0-9]+(?:[.-][A-Za-z0-9]+)*)?')\n"
                                        "SHA = re.compile(r'[0-9a-f]{40}')\n"
                                        'MAX_ASSET = 2 * 1024**3\n'
                                        '\n'
                                        '\n'
                                        'def version_for_tag(tag):\n'
                                        "    if not tag.startswith('v') or not VERSION.fullmatch(tag[1:]):\n"
                                        "        raise ValueError('Expected compiler tag v0.1.0 or "
                                        "v0.1.0-rc.1')\n"
                                        '    return tag[1:]\n'
                                        '\n'
                                        '\n'
                                        'def archive_name(version, target):\n'
                                        '    if not VERSION.fullmatch(version) or target not in TARGETS:\n'
                                        "        raise ValueError('Invalid compiler version or target')\n"
                                        "    return f'ultima-{version}-{target}{TARGETS[target]}'\n"
                                        '\n'
                                        '\n'
                                        'def regular(path):\n'
                                        '    info = path.lstat()\n'
                                        '    if (not stat.S_ISREG(info.st_mode) or getattr(info, '
                                        "'st_file_attributes', 0) & 0x400\n"
                                        '            or not 0 < info.st_size < MAX_ASSET):\n'
                                        "        raise ValueError(f'Expected a nonempty regular release "
                                        "asset under 2 GiB: {path}')\n"
                                        '    return info.st_size\n'
                                        '\n'
                                        '\n'
                                        'def file_hash(path):\n'
                                        '    regular(path)\n'
                                        "    with path.open('rb') as stream:\n"
                                        "        return hashlib.file_digest(stream, 'sha256').hexdigest()\n"
                                        '\n'
                                        '\n'
                                        'def checksum_line(path):\n'
                                        "    return f'{file_hash(path)}  {path.name}\\n'\n"
                                        '\n'
                                        '\n'
                                        'def exact_directory(path, names):\n'
                                        '    info = path.lstat()\n'
                                        '    if not stat.S_ISDIR(info.st_mode) or getattr(info, '
                                        "'st_file_attributes', 0) & 0x400:\n"
                                        "        raise ValueError(f'Expected a regular directory: {path}')\n"
                                        '    actual = {p.name for p in path.iterdir()}\n'
                                        '    if actual != set(names):\n'
                                        "        raise ValueError(f'Unexpected or missing files in {path}: "
                                        "{sorted(actual ^ set(names))}')\n"
                                        '\n'
                                        '\n'
                                        'def record(dist, version, target):\n'
                                        '    name = archive_name(version, target)\n'
                                        '    exact_directory(dist, [name])\n'
                                        '    path = dist / name\n'
                                        "    with (dist / (name + '.sha256')).open('x', encoding='ascii', "
                                        "newline='\\n') as stream:\n"
                                        '        stream.write(checksum_line(path))\n'
                                        '\n'
                                        '\n'
                                        'def collect(artifacts, output, version):\n'
                                        '    """Verify precisely one checksummed archive per expected matrix '
                                        'job."""\n'
                                        "    exact_directory(artifacts, ['ultima-' + target for target in "
                                        'TARGETS])\n'
                                        '    verified = []\n'
                                        '    for target in TARGETS:\n'
                                        "        directory = artifacts / ('ultima-' + target)\n"
                                        '        name = archive_name(version, target)\n'
                                        "        exact_directory(directory, [name, name + '.sha256'])\n"
                                        '        path, sidecar = directory / name, directory / (name + '
                                        "'.sha256')\n"
                                        '        if regular(sidecar) != 64 + 2 + len(name) + 1:\n'
                                        "            raise ValueError(f'Invalid checksum record: "
                                        "{sidecar}')\n"
                                        '        line = checksum_line(path)\n'
                                        "        if sidecar.read_bytes() != line.encode('ascii'):\n"
                                        "            raise ValueError(f'Archive checksum mismatch: {name}')\n"
                                        '        verified.append((path, line))\n'
                                        '    output.mkdir()  # Never overwrite an existing release staging '
                                        'directory.\n'
                                        '    try:\n'
                                        '        for path, line in verified:\n'
                                        '            dest = output / path.name\n'
                                        '            shutil.copyfile(path, dest)\n'
                                        '            if checksum_line(dest) != line:\n'
                                        "                raise ValueError(f'Archive changed during staging: "
                                        "{path.name}')\n"
                                        "        (output / 'SHA256SUMS.txt').write_text(''.join(sorted(line "
                                        "for _, line in verified)), encoding='ascii', newline='\\n')\n"
                                        '    except BaseException:\n'
                                        '        shutil.rmtree(output)\n'
                                        '        raise\n'
                                        '    return [output / path.name for path, _ in verified] + [output / '
                                        "'SHA256SUMS.txt']\n"
                                        '\n'
                                        '\n'
                                        'def gh(*args):\n'
                                        "    return subprocess.check_output(['gh', *map(str, args)], "
                                        'text=True)\n'
                                        '\n'
                                        '\n'
                                        'def api(endpoint):\n'
                                        "    return json.loads(gh('api', endpoint))\n"
                                        '\n'
                                        '\n'
                                        'def check_tag(repo, tag, commit):\n'
                                        '    if not SHA.fullmatch(commit):\n'
                                        "        raise ValueError('Expected the checked-out commit SHA')\n"
                                        "    obj = api(f'repos/{repo}/git/ref/tags/{tag}')['object']\n"
                                        '    for _ in range(8):\n'
                                        "        if obj['type'] == 'commit' and obj['sha'] == commit:\n"
                                        '            return\n'
                                        "        if obj['type'] != 'tag' or not SHA.fullmatch(obj['sha']):\n"
                                        '            break\n'
                                        '        obj = '
                                        'api(f\'repos/{repo}/git/tags/{obj["sha"]}\')[\'object\']\n'
                                        "    raise ValueError('Remote tag does not identify the verified "
                                        "build commit')\n"
                                        '\n'
                                        '\n'
                                        'def verify_uploaded(assets, expected):\n'
                                        '    if not isinstance(assets, list) or len(assets) != '
                                        'len(expected):\n'
                                        "        raise ValueError('Unexpected number of uploaded release "
                                        "assets')\n"
                                        '    seen = set()\n'
                                        '    for asset in assets:\n'
                                        "        name = asset.get('name')\n"
                                        '        if name not in expected or name in seen:\n'
                                        "            raise ValueError(f'Unexpected or duplicate uploaded "
                                        "asset: {name}')\n"
                                        '        seen.add(name)\n'
                                        '        size, digest = expected[name]\n'
                                        "        if (asset.get('state') != 'uploaded' or asset.get('size') "
                                        '!= size\n'
                                        "                or asset.get('digest') != 'sha256:' + digest):\n"
                                        "            raise ValueError(f'Uploaded asset verification failed: "
                                        "{name}')\n"
                                        '\n'
                                        '\n'
                                        'def publish(repo, tag, commit, artifacts, output):\n'
                                        '    version = version_for_tag(tag)\n'
                                        "    if not re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', repo):\n"
                                        "        raise ValueError('Expected GitHub OWNER/REPO')\n"
                                        '    files = collect(artifacts, output, version)\n'
                                        '    expected = {path.name: (regular(path), file_hash(path)) for '
                                        'path in files}\n'
                                        '    check_tag(repo, tag, commit)\n'
                                        "    preview = '-' in version\n"
                                        "    notes = ('Prebuilt Ultima production compiler and build driver "
                                        "for Windows x64, Linux x64 '\n"
                                        "             'and Apple Silicon macOS. Extract the archive for your "
                                        "platform; see '\n"
                                        "             '`ultima/share/doc/ultima/compiler-installation.md` "
                                        "for SDK requirements and usage. '\n"
                                        "             'Verify the archive using SHA256SUMS.txt. LLVM and "
                                        "Clang are bundled; native '\n"
                                        "             'system libraries and platform SDKs are still "
                                        "required. The VS Code extension '\n"
                                        "             'and experimental self-hosted compiler are not "
                                        "included.')\n"
                                        '    # gh release create refuses an existing release. Never upload '
                                        'with --clobber\n'
                                        '    # or delete an existing draft/release as part of an automated '
                                        'retry.\n'
                                        "    gh('release', 'create', tag, *files, '--repo', repo, '--draft', "
                                        "'--verify-tag',\n"
                                        "       '--latest=false', '--title', 'Ultima ' + version, '--notes', "
                                        'notes,\n'
                                        "       *(['--prerelease'] if preview else []))\n"
                                        "    # The server's own hashes protect the transfer. Failure leaves "
                                        'a draft,\n'
                                        '    # never a publicly visible partially uploaded compiler '
                                        'release.\n'
                                        "    draft = json.loads(gh('release', 'view', tag, '--repo', repo,\n"
                                        "                          '--json', "
                                        "'databaseId,isDraft,isPrerelease,tagName'))\n"
                                        "    release_id = draft.get('databaseId')\n"
                                        '    if (type(release_id) is not int or release_id <= 0 or '
                                        "draft.get('tagName') != tag\n"
                                        "            or draft.get('isDraft') is not True or "
                                        "draft.get('isPrerelease') is not preview):\n"
                                        "        raise ValueError('Expected a new draft for the exact "
                                        "compiler tag')\n"
                                        '    '
                                        "verify_uploaded(api(f'repos/{repo}/releases/{release_id}/assets?per_page=100'), "
                                        'expected)\n'
                                        '    check_tag(repo, tag, commit)\n'
                                        "    gh('release', 'edit', tag, '--repo', repo, '--draft=false', "
                                        "'--verify-tag',\n"
                                        "       '--latest=false' if preview else '--latest')\n"
                                        "    print(f'Published "
                                        "https://github.com/{repo}/releases/tag/{tag}')\n"
                                        '\n'
                                        '\n'
                                        'def main():\n'
                                        '    parser = argparse.ArgumentParser(description=__doc__)\n'
                                        "    subs = parser.add_subparsers(dest='command', required=True)\n"
                                        "    p = subs.add_parser('version'); p.add_argument('--tag', "
                                        'required=True)\n'
                                        "    p = subs.add_parser('record'); p.add_argument('--dist', "
                                        'type=Path, required=True)\n'
                                        "    p.add_argument('--version', required=True); "
                                        "p.add_argument('--target', required=True)\n"
                                        "    p = subs.add_parser('publish')\n"
                                        "    for arg in ('repo', 'tag', 'commit'):\n"
                                        "        p.add_argument('--' + arg, required=True)\n"
                                        "    for arg in ('artifacts', 'output'):\n"
                                        "        p.add_argument('--' + arg, type=Path, required=True)\n"
                                        '    args = parser.parse_args()\n'
                                        '    try:\n'
                                        "        if args.command == 'version':\n"
                                        '            print(version_for_tag(args.tag))\n'
                                        "        elif args.command == 'record':\n"
                                        '            record(args.dist, args.version, args.target)\n'
                                        '        else:\n'
                                        '            publish(args.repo, args.tag, args.commit, '
                                        'args.artifacts, args.output)\n'
                                        '    except (OSError, ValueError, KeyError, TypeError, '
                                        'subprocess.SubprocessError) as exc:\n'
                                        "        parser.exit(1, f'Compiler release failed: {exc}\\n')\n"
                                        '\n'
                                        '\n'
                                        "if __name__ == '__main__':\n"
                                        '    main()\n'))}

def inspect_path(path, root):
    for item in (path, *path.parents):
        if item == root:
            break
        try:
            info = item.lstat()
        except FileNotFoundError:
            if item == path:
                continue
            raise
        if stat.S_ISLNK(info.st_mode) or getattr(info, 'st_file_attributes', 0) & 0x400:
            raise ValueError('symlink or reparse point')
        if item == path and not stat.S_ISREG(info.st_mode):
            raise ValueError('not a regular file')
        if item != path and not stat.S_ISDIR(info.st_mode):
            raise ValueError('parent is not a directory')


def plan_file(path, kind, payload):
    old = path.read_bytes() if path.exists() else None
    if kind == 'created':
        accepted, result = payload
        new = result.encode('utf-8')
        if old is None:
            return old, new
        normalized = old.replace(b'\r\n', b'\n')
        if normalized == new:
            return old, old
        if hashlib.sha256(normalized).hexdigest() not in accepted:
            raise ValueError('created file differs from every known distribution version; rebase required')
        text = result
    else:
        if old is None:
            raise ValueError('expected existing source file')
        text = old.decode('utf-8').replace('\r\n', '\n')
        for index, variants in enumerate(payload, 1):
            final = variants[-1]
            if text.count(final) == 1:
                continue
            # Prefer the most recent exact context. Earlier insertion
            # contexts may be substrings of later ones.
            for candidate in reversed(variants[:-1]):
                if text.count(candidate) == 1:
                    text = text.replace(candidate, final, 1)
                    break
            else:
                raise ValueError(f'context {index} differs from expected source; rebase required')
    if b'\r\n' in old and b'\n' not in old.replace(b'\r\n', b''):
        text = text.replace('\n', '\r\n')
    return old, text.encode('utf-8')


def atomic_write(path, data, mode):
    fd, tmp = tempfile.mkstemp(prefix='.ultima-', dir=path.parent)
    try:
        with os.fdopen(fd, 'wb') as stream:
            stream.write(data)
        os.chmod(tmp, stat.S_IMODE(mode))
        os.replace(tmp, path)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group()
    group.add_argument('--check', action='store_true')
    group.add_argument('--apply', action='store_true')
    parser.add_argument('--root', type=Path, default=Path.cwd())
    args = parser.parse_args()
    root = args.root.resolve()
    if not (root / 'CMakeLists.txt').is_file() or not (root / 'src/driver/compiler_driver.c').is_file():
        parser.error('Run from the Ultima repository root')
    planned, errors = [], []
    for name, (kind, payload) in CHANGES.items():
        path = root / name
        try:
            inspect_path(path, root)
            old, new = plan_file(path, kind, payload)
            if old != new:
                planned.append((path, old, new, path.stat().st_mode if old is not None else 0o644))
        except (OSError, ValueError) as exc:
            errors.append(f'{name}: {exc}')
    if errors:
        print('Patch refused before writing:')
        for error in errors:
            print('  ' + error)
        return 1
    print(f'Preflight passed: {len(planned)} files to update, {len(CHANGES)-len(planned)} already current.')
    if args.check:
        return 0
    try:
        for path, old, _, _ in planned:
            inspect_path(path, root)
            if (path.read_bytes() if path.exists() else None) != old:
                raise ValueError(f'{path} changed during preflight')
    except (OSError, ValueError) as exc:
        print(f'Patch refused before writing: {exc}')
        return 1
    written = []
    try:
        for path, old, new, mode in planned:
            if old is None:
                with path.open('xb') as stream:
                    try:
                        stream.write(new)
                    except OSError:
                        stream.close()
                        path.unlink()
                        raise
            else:
                atomic_write(path, new, mode)
            written.append((path, old, mode))
    except OSError as exc:
        print(f'Write failed: {exc}; attempting rollback')
        for path, old, mode in reversed(written):
            try:
                if old is None:
                    path.unlink()
                else:
                    atomic_write(path, old, mode)
            except OSError as rollback_error:
                print(f'Rollback failed for {path}: {rollback_error}')
        return 1
    print(f'Updated {len(written)} files.')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
