#!/usr/bin/env python3
"""Retrieve version-matched LLVM redistribution licenses for compiler releases.
Run from the repository root. --check is read-only.
"""
import argparse
import hashlib
import os
from pathlib import Path
import stat
import tempfile

CHANGES = {'docs/compiler-installation.md': ('created',
                                   (('d2d5245ff5e420be7394f543dcb8d62e31628d68abb16f0a3c7bdd09d0c55f35',),
                                    '# Compiler installation\n'
                                    '\n'
                                    'The production compiler (`Ultima`) and build driver (`UltimaBuild`) can '
                                    'be\n'
                                    'built for an executable-relative installation. This is separate from the\n'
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
                                    "Do not download GitHub's automatically generated source-code archives if "
                                    'you\n'
                                    'want the prebuilt compiler. The editor VSIX is a different download.\n'
                                    '\n'
                                    '### Native prerequisites\n'
                                    '\n'
                                    '- Windows: install Visual Studio Build Tools with the C++ workload, MSVC\n'
                                    '  x64 tools and a Windows SDK. Run the commands in Developer PowerShell '
                                    'for\n'
                                    '  VS or an x64 native tools command prompt with PowerShell launched from '
                                    'it.\n'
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
                                    '- macOS: install the Xcode Command Line Tools (`xcode-select --install`) '
                                    'or\n'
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
                                    '`shasum -a 256 ultima-0.1.0-macos-arm64.tar.gz`. Compare it against the\n'
                                    'matching line of `SHA256SUMS.txt` before extracting.\n'
                                    '\n'
                                    '```sh\n'
                                    '# Linux: use this filename; on macOS substitute the macos-arm64 archive.\n'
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
                                    'The final program output is `Hello, world!`. Compiler progress and link\n'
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
                                    'Keep the previous version until your projects build successfully with the '
                                    'new\n'
                                    'one. The compiler does not require the editor extension, an account, or\n'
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
                                    'On Windows use the absolute path to your Clang executable and LLVM CMake\n'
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
                                    '`install_name_tool` and ad-hoc `codesign`; Windows uses the native CMake '
                                    'PE\n'
                                    'scanner with LLVM objdump (or dumpbin). Use a current CMake release.\n'
                                    '\n'
                                    'The bundle must be built on the target platform. Libraries outside the '
                                    'LLVM\n'
                                    'toolchain roots must be explicitly approved with `--extra-root`; repeat\n'
                                    '`--license` for the corresponding third-party redistribution notices. Do '
                                    'not\n'
                                    'copy proprietary system SDKs or toolchains into the archive. The bundler\n'
                                    'rejects missing or conflicting dependencies and checks that the staged\n'
                                    'binaries resolve bundled LLVM libraries rather than the build-host LLVM.\n'
                                    'The output directory must not exist. The original install stage remains\n'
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
                                    'Native system libraries and platform SDKs remain prerequisites: Windows\n'
                                    'requires the appropriate MSVC/Windows SDK development environment for\n'
                                    'linking, macOS needs the Xcode Command Line Tools or SDK, and Linux '
                                    'needs\n'
                                    'compatible libc, distro-provided shared libraries (such as zlib or '
                                    'libstdc++),\n'
                                    'system development libraries and a native linker for the\n'
                                    'default link mode. This is not a universal cross-compilation SDK. Verify '
                                    'all redistribution notices before publication.\n'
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
                                    '`ultima/` directory. The platform and architecture come from the native\n'
                                    'packaging Python process; run on the intended target architecture. The\n'
                                    'output directory must be outside the bundle and on a filesystem '
                                    'supporting\n'
                                    'hard links. Existing archives are never overwritten.\n'
                                    '\n'
                                    'The archive builder rejects symlinks, reparse points, case-colliding or\n'
                                    'nonportable paths, missing required components and empty licenses. It\n'
                                    'extracts its own archive to an unrelated temporary directory with '
                                    'spaces,\n'
                                    "checks each file's size and SHA-256 against the original inventory, and\n"
                                    'runs native smoke tests using that extracted installation. Publication\n'
                                    'requires Clang resource and LLD checks, a native C program, positive and\n'
                                    'negative Ultima source checks, object and depfile generation, '
                                    'runtime-object\n'
                                    'and runtime-source linking, the shipped hello-world example, a multi-unit '
                                    'UltimaBuild program, and a program\n'
                                    'using the packaged vector library. Each executable must return zero and\n'
                                    'print the expected value. The original bundle is not modified.\n'
                                    '\n'
                                    'The packaging host still needs its native SDK/system libraries; on '
                                    'Windows\n'
                                    'run in a configured developer environment. The smoke tests clear '
                                    'compiler\n'
                                    'and dynamic-loader environment overrides but retain native SDK settings '
                                    'and\n'
                                    'PATH for system tools. They are not a substitute for testing a release on '
                                    'a\n'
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
                                    'and creates validated archives independently of the editor workflow. Run '
                                    'it\n'
                                    'from Actions using **Run workflow** and an archive version such as '
                                    '`0.1.0-dev`.\n'
                                    'The first native matrix covers Windows x64, Linux x64 and macOS arm64. It '
                                    'uses\n'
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
                                    'mandatory smoke suite on the extracted archive. Only a successful build\n'
                                    'uploads its platform archive under Actions artifacts. A failing platform\n'
                                    'retains its build log and cannot upload a passing artifact. Manual runs '
                                    'do not\n'
                                    'create GitHub Releases, modify tags or publish the extension. Tagged '
                                    'runs\n'
                                    'use the publication gate described below.\n'
                                    '\n'
                                    'The same pipeline can be run locally with Python 3.11+, Ninja, CMake and '
                                    'the\n'
                                    'native SDK environment (including a developer environment on Windows):\n'
                                    '\n'
                                    '```sh\n'
                                    'python tools/build_compiler_release.py --version 0.1.0-dev --work '
                                    '/path/to/new-work-directory --llvm-root /path/to/llvm\n'
                                    '```\n'
                                    '\n'
                                    'Omit `--llvm-root` to use the pinned archive on a supported native host; '
                                    'this\n'
                                    'requires `curl`, `tar` and space for the development SDK and staged '
                                    'packages.\n'
                                    'The automatic download also retrieves LLVM, Clang, LLD and runtime '
                                    'component\n'
                                    "licenses from the release's exact upstream source commit, because binary\n"
                                    'SDKs may not contain the main license. The build retains notices supplied '
                                    'in\n'
                                    'the SDK and refuses a missing or malformed required license download.\n'
                                    'The work directory must not already exist. `--license` may be repeated '
                                    'for\n'
                                    'additional redistribution notices. When using an existing `--llvm-root`,\n'
                                    'no upstream license download is attempted; supply matching notices '
                                    'explicitly\n'
                                    'if that SDK lacks its own license. Review all third-party redistribution\n'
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
                                    'the failure before retrying. The workflow never automatically overwrites '
                                    'or\n'
                                    'deletes existing release assets. Manual workflow runs remain '
                                    'artifact-only.\n'
                                    'The editor and Marketplace workflows are independent.\n'
                                    '\n'
                                    "Users can download the compiler from the repository's Releases page. On\n"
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
                                           "        temp = tempfile.TemporaryDirectory(prefix='ultima release "
                                           "build ')\n"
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
                                           '    @staticmethod\n'
                                           '    def fixture_license():\n'
                                           '        # Synthetic transport fixture, not an actual '
                                           'redistribution license.\n'
                                           "        return (b'The LLVM Project is under the Apache License "
                                           "v2.0 with LLVM Exceptions\\n'\n"
                                           "                b'END OF TERMS AND CONDITIONS\\nLLVM Exceptions to "
                                           "the Apache 2.0 License\\n'\n"
                                           "                b'Legacy LLVM License\\nUniversity of "
                                           "Illinois/NCSA\\n' + b'x' * 8100)\n"
                                           '\n'
                                           '    def test_upstream_licenses_use_exact_source_revision(self):\n'
                                           '        self.work.mkdir()\n'
                                           '        requests = []\n'
                                           '        def download(*args, **kwargs):\n'
                                           '            requests.append(args)\n'
                                           "            Path(args[args.index('--output') + "
                                           '1]).write_bytes(self.fixture_license())\n'
                                           "        with patch.object(release, 'run', side_effect=download):\n"
                                           '            notices = release.upstream_licenses(self.work)\n'
                                           '        self.assertEqual(len(notices), '
                                           'len(release.LLVM_LICENSE_COMPONENTS))\n'
                                           '        for component, path, args in '
                                           'zip(release.LLVM_LICENSE_COMPONENTS, notices, requests):\n'
                                           '            self.assertEqual(path.name, component + '
                                           "'-LICENSE.TXT')\n"
                                           '            self.assertEqual(args[-1], '
                                           "'https://raw.githubusercontent.com/llvm/llvm-project/'\n"
                                           "                             + release.LLVM_SOURCE_COMMIT + '/' + "
                                           "component + '/LICENSE.TXT')\n"
                                           '            self.assertEqual(path.read_bytes(), '
                                           'self.fixture_license())\n'
                                           "            self.assertIn('=https', args)\n"
                                           '\n'
                                           '    def '
                                           'test_automatic_sdk_without_main_license_keeps_notices(self):\n'
                                           "        (self.prefix / 'LICENSE.TXT').unlink()\n"
                                           "        notice = self.prefix / 'lib/clang/23/share/NOTICE.txt'\n"
                                           '        notice.parent.mkdir(parents=True)\n'
                                           "        notice.write_text('Additional SDK notice')\n"
                                           "        extra = self.root / 'extra-NOTICE.txt'; "
                                           "extra.write_text('Additional explicit notice')\n"
                                           '        calls = []\n'
                                           '        def run(*args, **kw):\n'
                                           "            if args[0] == 'curl':\n"
                                           "                Path(args[args.index('--output') + "
                                           '1]).write_bytes(self.fixture_license())\n'
                                           '                return\n'
                                           '            self.fake_run(calls)(*args, **kw)\n'
                                           "        with patch.object(release, 'provision', "
                                           'return_value=self.prefix), \\\n'
                                           "                patch.object(release, 'run', side_effect=run), "
                                           "patch.dict(os.environ, {'SDKROOT': 'native-sdk'}):\n"
                                           '            result = release.build_release(self.target, '
                                           'self.version, self.work, licenses=[extra])\n'
                                           '        self.assertTrue(result.is_file())\n'
                                           '        command = calls[5][0]\n'
                                           '        licenses = [command[i+1] for i, arg in enumerate(command) '
                                           "if arg == '--license']\n"
                                           '        self.assertIn(str(notice.resolve()), licenses)\n'
                                           '        self.assertIn(str(extra.resolve()), licenses)\n'
                                           '        self.assertEqual(len(licenses), '
                                           'len(release.LLVM_LICENSE_COMPONENTS) + 2)\n'
                                           '\n'
                                           '    def test_bad_license_download_blocks_build(self):\n'
                                           "        (self.prefix / 'LICENSE.TXT').unlink()\n"
                                           '        for fail in (False, True):\n'
                                           '            def run(*args, **kw):\n'
                                           "                self.assertEqual(args[0], 'curl', 'Must not "
                                           "configure after notice failure')\n"
                                           '                if fail:\n'
                                           '                    raise subprocess.CalledProcessError(1, args)\n'
                                           "                Path(args[args.index('--output') + "
                                           "1]).write_bytes(b'<html>Not found</html>')\n"
                                           "            with patch.object(release, 'provision', "
                                           'return_value=self.prefix), \\\n'
                                           "                    patch.object(release, 'run', "
                                           'side_effect=run):\n'
                                           '                with self.assertRaises((ValueError, '
                                           'subprocess.CalledProcessError)):\n'
                                           '                    release.build_release(self.target, '
                                           'self.version, self.work)\n'
                                           "            self.assertFalse((self.work / 'build').exists())\n"
                                           "            self.assertFalse((self.work / 'dist').exists())\n"
                                           '            shutil.rmtree(self.work)\n'
                                           '\n'
                                           '    def test_local_sdk_explicit_notice_stays_offline(self):\n'
                                           "        (self.prefix / 'LICENSE.TXT').unlink()\n"
                                           "        notice = self.root / 'local-LICENSE.txt'; "
                                           "notice.write_text('Local SDK notice')\n"
                                           '        calls = []\n'
                                           "        with patch.object(release, 'run', "
                                           'side_effect=self.fake_run(calls)), \\\n'
                                           "                patch.object(release, 'upstream_licenses', "
                                           "side_effect=AssertionError('unexpected download')), \\\n"
                                           "                patch.dict(os.environ, {'SDKROOT': "
                                           "'native-sdk'}):\n"
                                           '            result = release.build_release(self.target, '
                                           'self.version, self.work, self.prefix, [notice])\n'
                                           '        self.assertTrue(result.is_file())\n'
                                           '        self.assertIn(str(notice.resolve()), calls[5][0])\n'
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
                                           "        with self.assertRaisesRegex(ValueError, 'Expected one LLVM "
                                           "development archive'):\n"
                                           '            release.find_llvm(self.root)\n'
                                           '\n'
                                           '    def test_invalid_input_does_not_create_work(self):\n'
                                           "        for target, version in [('wrong', self.version), "
                                           "(self.target, '../bad')]:\n"
                                           '            with self.assertRaises(ValueError):\n'
                                           '                release.build_release(target, version, self.work, '
                                           'self.prefix)\n'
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
                                           "'ultima-distribution-Release.txt').write_text('\\n'.join(lines) + "
                                           "'\\n')\n"
                                           "            if str(ROOT / 'tools/package_compiler.py') in map(str, "
                                           'args):\n'
                                           '                if fail:\n'
                                           '                    raise subprocess.CalledProcessError(1, args)\n'
                                           "                dist = Path(args[args.index('--output-dir') + 1]); "
                                           'dist.mkdir()\n'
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
                                           "    @unittest.skipUnless(os.name != 'nt' and shutil.which('cmake') "
                                           "and shutil.which('ninja') and shutil.which('clang'),\n"
                                           "                         'requires Unix CMake, Ninja and Clang')\n"
                                           '    def test_unix_shared_llvm_cmake_target(self):\n'
                                           '        # Exercise the actual production CMake configuration using '
                                           'a stand-in\n'
                                           '        # exported LLVM target. This is configuration-only, not '
                                           'native linking.\n'
                                           "        self.config.write_text('set(LLVM_PACKAGE_VERSION "
                                           "23.1.4)\\n'\n"
                                           "                               'add_library(LLVM SHARED "
                                           "IMPORTED)\\n'\n"
                                           "                               'set_target_properties(LLVM "
                                           'PROPERTIES IMPORTED_LOCATION "\' + self.library.as_posix() + '
                                           '\'")\\n\')\n'
                                           "        command = ['cmake', '-S', str(ROOT), '-B', str(self.work), "
                                           "'-G', 'Ninja',\n"
                                           "                   '-DCMAKE_C_COMPILER=' + shutil.which('clang'), "
                                           "'-DCMAKE_BUILD_TYPE=Release',\n"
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
                                      '# Source commit identified by the official llvmorg-23.1.4 release tag.\n'
                                      '# Use the commit rather than a moving branch or a host installation.\n'
                                      "LLVM_SOURCE_COMMIT = '7a941dfb2877a0b8cf30323fefa85ad019e0b0f5'\n"
                                      "LLVM_LICENSE_COMPONENTS = ('llvm', 'clang', 'lld', 'compiler-rt',\n"
                                      "                           'libcxx', 'libcxxabi', 'libunwind')\n"
                                      '# Official LLVM release development archives (not the Windows '
                                      'installer).\n'
                                      '# '
                                      'https://github.com/llvm/llvm-project/releases/expanded_assets/llvmorg-23.1.4\n'
                                      'LLVM_ARCHIVES = {\n'
                                      "    'windows-x64': ('clang+llvm-23.1.4-x86_64-pc-windows-msvc.tar.xz',\n"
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
                                      "        raise ValueError(f'LLVM archive SHA-256 mismatch: {path.name}: "
                                      "{actual}')\n"
                                      '\n'
                                      '\n'
                                      'def llvm_config(prefix):\n'
                                      "    configs = [prefix / directory / 'cmake/llvm/LLVMConfig.cmake'\n"
                                      "               for directory in ('lib', 'lib64')]\n"
                                      '    found = [path for path in configs if path.is_file()]\n'
                                      '    if len(found) != 1:\n'
                                      "        raise ValueError(f'Expected exactly one LLVM development CMake "
                                      "package under {prefix}')\n"
                                      '    return found[0]\n'
                                      '\n'
                                      '\n'
                                      'def find_llvm(extracted):\n'
                                      '    # Accept a flat archive or a single enclosing release directory. Do '
                                      'not\n'
                                      '    # search the host PATH or pick an arbitrary installation from the '
                                      'disk.\n'
                                      '    candidates = []\n'
                                      '    for prefix in [extracted, *sorted(p for p in extracted.iterdir() if '
                                      'p.is_dir())]:\n'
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
                                      'def sdk_notices(prefix):\n'
                                      '    # Retain upstream notices even when the main project license is '
                                      'absent.\n'
                                      "    # Include Clang's resource tree, where runtime notices may be "
                                      'installed.\n'
                                      '    candidates = list(prefix.iterdir())\n'
                                      "    for directory in ('share', 'licenses', 'lib/clang', "
                                      "'lib64/clang'):\n"
                                      '        base = prefix / directory\n'
                                      '        if base.is_dir():\n'
                                      "            candidates.extend(base.rglob('*'))\n"
                                      '    return sorted({p for p in candidates\n'
                                      "                   if p.name.lower().startswith(('license', 'licence', "
                                      "'copying', 'notice'))\n"
                                      '                   and p.is_file() and p.stat().st_size\n'
                                      '                   and p.resolve().is_relative_to(prefix.resolve())})\n'
                                      '\n'
                                      '\n'
                                      'def license_files(prefix):\n'
                                      '    # An existing local SDK may be a different LLVM version. Never '
                                      'substitute\n'
                                      "    # the pinned release's license for that SDK without the caller's "
                                      'approval.\n'
                                      '    notices = sdk_notices(prefix)\n'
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
                                      'def upstream_licenses(work):\n'
                                      '    # Some official binary SDKs omit the main license. Retrieve the '
                                      'unmodified\n'
                                      '    # component licenses from the exact upstream source revision '
                                      'instead.\n'
                                      "    directory = work / 'llvm-source-licenses'\n"
                                      '    directory.mkdir()\n'
                                      '    notices = []\n'
                                      '    for component in LLVM_LICENSE_COMPONENTS:\n'
                                      "        path = directory / (component + '-LICENSE.TXT')\n"
                                      "        url = (f'https://raw.githubusercontent.com/llvm/llvm-project/'\n"
                                      "               f'{LLVM_SOURCE_COMMIT}/{component}/LICENSE.TXT')\n"
                                      "        run('curl', '--fail', '--location', '--retry', '3', '--proto', "
                                      "'=https',\n"
                                      "            '--proto-redir', '=https', '--connect-timeout', '30', "
                                      "'--max-time', '120',\n"
                                      "            '--max-filesize', '1048576', '--output', path, url)\n"
                                      '        data = path.read_bytes()\n'
                                      '        # Reject error pages, incomplete responses and obviously wrong '
                                      'files.\n'
                                      '        # These checks are not an independently pinned content hash.\n'
                                      '        if not 8000 <= len(data) <= 1048576 or any(marker not in data '
                                      'for marker in (\n'
                                      "                b'The LLVM Project is under the Apache License v2.0 "
                                      "with LLVM Exceptions',\n"
                                      "                b'END OF TERMS AND CONDITIONS', b'LLVM Exceptions to "
                                      "the Apache 2.0 License',\n"
                                      "                b'Legacy LLVM License', b'University of "
                                      "Illinois/NCSA')):\n"
                                      "            raise ValueError(f'Invalid or incomplete upstream LLVM "
                                      "license: {component}')\n"
                                      "        data.decode('utf-8')\n"
                                      "        print(f'LLVM notice {component}: SHA-256 "
                                      "{hashlib.sha256(data).hexdigest()}', flush=True)\n"
                                      '        notices.append(path)\n'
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
                                      "            raise ValueError(f'Missing LLVM development SDK component: "
                                      "{path}')\n"
                                      '    return config, clang\n'
                                      '\n'
                                      '\n'
                                      'def build_release(target, version, work, llvm_root=None, licenses=()):\n'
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
                                      '    explicit = [p.resolve() for p in licenses]\n'
                                      '    if any(not p.is_file() or not p.stat().st_size for p in explicit):\n'
                                      "        raise ValueError('Missing or empty redistribution notice')\n"
                                      '    if llvm_root is None:\n'
                                      '        # The automatically downloaded SDK is version-matched to this '
                                      'source\n'
                                      '        # commit. Keep its own notices, plus the official component '
                                      'licenses.\n'
                                      '        notices = upstream_licenses(work) + sdk_notices(prefix) + '
                                      'explicit\n'
                                      '    else:\n'
                                      '        notices = explicit + sdk_notices(prefix) if explicit else '
                                      'license_files(prefix)\n'
                                      '    notices = list(dict.fromkeys(p.resolve() for p in notices))\n'
                                      '    if any(not p.is_file() or not p.stat().st_size for p in notices):\n'
                                      "        raise ValueError('Missing or empty redistribution notice')\n"
                                      "    build, stage, bundle, dist = (work / name for name in ('build', "
                                      "'stage', 'bundle', 'dist'))\n"
                                      '    env = os.environ.copy()\n'
                                      '    # Preserve SDK variables, not a build-machine override of the '
                                      'linker or\n'
                                      '    # compiler. Put the selected LLVM tools first for the build and '
                                      'scanner.\n'
                                      '    for key in list(env):\n'
                                      "        if key.upper().startswith(('ULTIMA_', 'DYLD_')) or key.upper() "
                                      'in (\n'
                                      "                'LD_LIBRARY_PATH', 'LD_PRELOAD', 'LD_AUDIT', 'CC', "
                                      "'CXX', 'CFLAGS', 'CXXFLAGS', 'LDFLAGS'):\n"
                                      '            del env[key]\n'
                                      "    env['PATH'] = str(clang.parent) + os.pathsep + env.get('PATH', '')\n"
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
                                      "    run('cmake', '--install', build, '--config', 'Release', '--prefix', "
                                      'stage,\n'
                                      "        '--component', 'UltimaToolchain', env=env)\n"
                                      '    # Confirm the metadata points at the selected SDK, not a globally '
                                      'installed\n'
                                      '    # LLVM package of a different version. The bundler checks matching '
                                      'majors.\n'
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
                                      "    run(sys.executable, ROOT / 'tools/package_compiler.py', '--bundle', "
                                      'bundle,\n'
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
                                      "    parser.add_argument('--llvm-root', type=Path, help='Use an existing "
                                      "native LLVM development SDK instead of downloading')\n"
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
            raise ValueError("expected Patch 7 file; apply the combined patch first")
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
