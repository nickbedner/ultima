# Compiler installation

The production compiler (`Ultima`) and build driver (`UltimaBuild`) can be
built for an executable-relative installation. This is separate from the
self-hosting compiler and the VS Code extension.

## Install a prebuilt compiler

Open the repository's [Releases page](https://github.com/nickbedner/ultima/releases)
and select a compiler version tag (`v0.1.0`, for example, once published).
Download the asset matching your OS and CPU architecture, plus `SHA256SUMS.txt`.
The example filenames below use version 0.1.0; substitute the actual version.

| Host | File |
| --- | --- |
| Windows x64 | `ultima-0.1.0-windows-x64.zip` |
| Linux x64 | `ultima-0.1.0-linux-x64.tar.gz` |
| macOS arm64 (Apple Silicon) | `ultima-0.1.0-macos-arm64.tar.gz` |

Intel macOS and other architectures are not included in the initial matrix.
Do not download GitHub's automatically generated source-code archives if you
want the prebuilt compiler. The editor VSIX is a different download.

### Native prerequisites

- Windows: install Visual Studio Build Tools with the C++ workload, MSVC
  x64 tools and a Windows SDK. Run the commands in Developer PowerShell for
  VS or an x64 native tools command prompt with PowerShell launched from it.
  A compatible Microsoft C/C++ runtime may also be needed to run the tools.
- Linux: use a compatible x64 system with the C development headers, libc,
  libstdc++, native linker and system shared libraries used by the release.
  The initial CI baseline is Ubuntu 24.04; older distributions are not
  guaranteed compatible. On Ubuntu, `sudo apt install build-essential`
  supplies the usual native development tools; additional system libraries
  may be required (see Dependency requirements below).
- macOS: install the Xcode Command Line Tools (`xcode-select --install`) or
  an appropriate Xcode SDK. The initial CI baseline is macOS 26 on ARM64.
  Earlier OS versions are not yet validated. The archives are not notarized;
  review the source and checksum before trusting the binaries, and follow
  macOS security prompts rather than disabling system security.

LLVM, Clang and LLD are bundled. You do not need a separate LLVM development
installation to use a complete release. Keep the entire directory together;
copying only the executable will break runtime and library discovery.

### Windows (PowerShell)

From the directory containing the downloaded archive:

```powershell
Get-FileHash -Algorithm SHA256 .\ultima-0.1.0-windows-x64.zip
```

Compare the printed hash with the corresponding line of `SHA256SUMS.txt`.
If it matches, extract to a new directory:

```powershell
Expand-Archive .\ultima-0.1.0-windows-x64.zip -DestinationPath .\ultima-install
$install = (Resolve-Path .\ultima-install\ultima).Path
$env:Path = "$install\bin;$env:Path"
New-Item -ItemType Directory .\hello-project
Set-Location .\hello-project
Copy-Item "$install\share\doc\ultima\hello.ult" .\hello.ult
Ultima --check hello.ult
Ultima hello.ult -o hello.exe
if ($LASTEXITCODE -eq 0) { .\hello.exe }
```

The PATH change is for this PowerShell session only. For future sessions,
add the extracted `bin` directory to your user PATH, or invoke the compiler
by its full path. Keep using the configured native SDK environment to link.

### Linux and macOS (shell)

From the download directory, calculate the archive checksum. On Linux use
`sha256sum ultima-0.1.0-linux-x64.tar.gz`; on macOS use
`shasum -a 256 ultima-0.1.0-macos-arm64.tar.gz`. Compare it against the
matching line of `SHA256SUMS.txt` before extracting.

```sh
# Linux: use this filename; on macOS substitute the macos-arm64 archive.
mkdir ultima-install
tar -xzf ultima-0.1.0-linux-x64.tar.gz -C ultima-install
install_dir="$(cd ultima-install/ultima && pwd)"
export PATH="$install_dir/bin:$PATH"
mkdir hello-project
cd hello-project
cp "$install_dir/share/doc/ultima/hello.ult" hello.ult
Ultima --check hello.ult && Ultima hello.ult -o hello && ./hello
```

The PATH change is for this shell session only. Add the same `bin` directory
to your shell startup configuration if desired. No root installation is needed.

### First program

The shipped `hello.ult` contains:

```ult
i64 main() {
  print("Hello, world!");
  return 0;
}
```

The final program output is `Hello, world!`. Compiler progress and link
messages may also appear. Each release must compile and run this packaged
example after archive extraction, along with the other smoke checks.

Use `Ultima --check hello.ult` for checking only, or
`Ultima -c hello.ult -o hello.obj` to emit a native object. For a multi-file
program use `UltimaBuild -j 2 -o game main.ult other.ult` (choose `game.exe`
on Windows). Copy the installed `lib/ultima/lib/` directory into your project
as `lib/` to use the source library's relative includes, such as
`include "lib/math.hult";`. See the language documentation for more examples.

### Troubleshooting and upgrades

If linking fails, verify the native SDK environment and system libraries.
If the tools cannot find the runtime, check that `bin/` and `lib/` remain
siblings under the extracted `ultima/` directory. Missing shared libraries
usually mean a damaged or incomplete archive or an incompatible host.
If the checksum differs, discard the download and obtain it again.
To upgrade, extract a new release into a separate directory and update PATH.
Keep the previous version until your projects build successfully with the new
one. The compiler does not require the editor extension, an account, or
network access during normal local compilation.

## Build and stage

Use a C23-capable Clang, CMake and an LLVM development installation exporting
`LLVM-C`, a Unix shared `LLVM` target, or Unix static native component libraries. Configure a separate portable build, for example:

```sh
cmake -S . -B build-portable -DCMAKE_C_COMPILER=clang -DLLVM_DIR=/path/to/llvm/lib/cmake/llvm -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DULTIMA_PORTABLE_TOOLCHAIN=ON
cmake --build build-portable --config Release --target Ultima UltimaBuild
cmake --install build-portable --config Release --prefix stage/ultima --component UltimaToolchain
```

On Windows use the absolute path to your Clang executable and LLVM CMake
package. Build the targets before installing. Use an empty staging directory
for each platform and configuration; installation is not a clean operation.
Ordinary development builds leave `ULTIMA_PORTABLE_TOOLCHAIN` disabled and
continue using build-tree paths. Portable binaries are intended to run from
an installed layout, not directly from the build tree.

## Layout

```text
ultima/
  LICENSE
  bin/
    Ultima
    UltimaBuild
  lib/ultima/
    ultima-runtime.obj
    src/runtime.c
    include/ultima_base.h
    include/cpu_features.h
    lib/                         # Ultima headers and native library sources
  share/doc/ultima/compiler-installation.md
  share/doc/ultima/hello.ult
```

Windows executables have the `.exe` extension. The runtime object is native
to the platform that built it. The runtime source and headers also support
explicit runtime-source compilation. Library headers still use the language's
source-relative include rules: copy the `lib/ultima/lib` directory into a
project as `lib/` to use existing `include "lib/math.hult";` examples without
editing their paths. Native support sources such as `memory.c` and `thread.c`
are provided for explicit linking; their existing platform restrictions apply.

## Dependency requirements

The CMake install step stages Ultima-owned files only. To assemble the native
LLVM dependency bundle, use Python 3.11 or newer and CMake 3.21 or newer:

```sh
python tools/bundle_compiler_dependencies.py --build build-portable --config Release --stage stage/ultima --output stage/ultima-bundled --license /path/to/LLVM-LICENSE.txt
```

For shared builds, the bundler uses the exact LLVM shared library from the selected CMake build,
Clang and the native LLD driver, and the complete Clang resource directory.
Clang and LLD must have the same LLVM major version. Override the Clang path
at configure time with `-DULTIMA_DISTRIBUTION_CLANG=/path/to/clang` if needed.
On Linux the packaging host needs `readelf`, `objdump`, and `patchelf` when
ELF search paths need changing. macOS packaging uses `otool`,
`install_name_tool` and ad-hoc `codesign`; Windows uses the native CMake PE
scanner with LLVM objdump (or dumpbin). Use a current CMake release.

The bundle must be built on the target platform. Libraries outside the LLVM
toolchain roots must be explicitly approved with `--extra-root`; repeat
`--license` for the corresponding third-party redistribution notices. Do not
copy proprietary system SDKs or toolchains into the archive. The bundler
rejects missing or conflicting dependencies and checks that the staged
binaries resolve bundled LLVM libraries rather than the build-host LLVM.
The output directory must not exist. The original install stage remains
unchanged if bundling fails.

The finished dependency layout adds `bin/clang`, the platform LLD driver,
`lib/clang/<version>/`, and shared libraries in `bin/` on Windows or `lib/`
on Unix. LLVM license and dependency notices are under `share/licenses/llvm/`.

End users do not need a separate LLVM installation for these packaged tools.
Native system libraries and platform SDKs remain prerequisites: Windows
requires the appropriate MSVC/Windows SDK development environment for
linking, macOS needs the Xcode Command Line Tools or SDK, and Linux needs
compatible libc, distro-provided shared libraries (such as zlib or libstdc++),
system development libraries and a native linker for the
default link mode. This is not a universal cross-compilation SDK. Verify all redistribution notices before publication.

## Release archives

After building, staging and bundling the native toolchain, run:

```sh
python tools/package_compiler.py --bundle stage/ultima-bundled --output-dir dist --version 0.1.0
```

The output is `ultima-0.1.0-<os>-<arch>.zip` on Windows or
`ultima-0.1.0-<os>-<arch>.tar.gz` on Linux and macOS, containing one
`ultima/` directory. The platform and architecture come from the native
packaging Python process; run on the intended target architecture. The
output directory must be outside the bundle and on a filesystem supporting
hard links. Existing archives are never overwritten.

The archive builder rejects symlinks, reparse points, case-colliding or
nonportable paths, missing required components and empty licenses. It
extracts its own archive to an unrelated temporary directory with spaces,
checks each file's size and SHA-256 against the original inventory, and
runs native smoke tests using that extracted installation. Publication
requires Clang resource and LLD checks, a native C program, positive and
negative Ultima source checks, object and depfile generation, runtime-object
and runtime-source linking, the shipped hello-world example, a multi-unit UltimaBuild program, and a program
using the packaged vector library. Each executable must return zero and
print the expected value. The original bundle is not modified.

The packaging host still needs its native SDK/system libraries; on Windows
run in a configured developer environment. The smoke tests clear compiler
and dynamic-loader environment overrides but retain native SDK settings and
PATH for system tools. They are not a substitute for testing a release on a
separate machine without LLVM installed. A smoke failure prevents creation
of the final archive. GitHub publication and the release checksum list are
separate steps.

Run archive unit tests without LLVM development headers:

```sh
python -m unittest discover -s tests -p test_compiler_package.py
```

## Native compiler CI

The **Ultima Compiler** GitHub Actions workflow builds the production tools
and creates validated archives independently of the editor workflow. Run it
from Actions using **Run workflow** and an archive version such as `0.1.0-dev`.
The first native matrix covers Windows x64, Linux x64 and macOS arm64. It uses
pinned LLVM 23.1.4 development archives (with SHA-256 verification) rather
than toolchain-only installers or an unrelated runner LLVM. Intel macOS is
not yet included in this matrix. Runner system libraries and SDKs are still
required. On Unix the portable build accepts the shared `LLVM` CMake target
when `LLVM-C` is not exported. Unix SDKs with static native component libraries
are also supported for production distribution (`BUILD_TESTING=OFF`); a matching
Clang C++ linker driver is required. Static LLVM archives are linked into Ultima,
not copied into the release. The dependency scan and extracted compiler smoke
tests still run. Shared LLVM remains required for the bootstrap regression build.

The workflow runs packaging regression tests, configures a Release build,
installs the toolchain component, bundles native dependencies, and runs the
mandatory smoke suite on the extracted archive. Only a successful build
uploads its platform archive under Actions artifacts. A failing platform
retains its build log and cannot upload a passing artifact. Manual runs do not
create GitHub Releases, modify tags or publish the extension. Tagged runs
use the publication gate described below.

The same pipeline can be run locally with Python 3.11+, Ninja, CMake and the
native SDK environment (including a developer environment on Windows):

```sh
python tools/build_compiler_release.py --version 0.1.0-dev --work /path/to/new-work-directory --llvm-root /path/to/llvm
```

Omit `--llvm-root` to use the pinned archive on a supported native host; this
requires `curl`, `tar` and space for the development SDK and staged packages.
The automatic download also retrieves LLVM, Clang, LLD and runtime component
licenses from the release's exact upstream source commit, because binary
SDKs may not contain the main license. The build retains notices supplied in
the SDK and refuses a missing or malformed required license download.
The work directory must not already exist. `--license` may be repeated for
additional redistribution notices. When using an existing `--llvm-root`,
no upstream license download is attempted; supply matching notices explicitly
if that SDK lacks its own license. Review all third-party redistribution
requirements before public release. The resulting tested archive is under
`dist/` inside the work directory. A successful run is not proof of support
on all OS versions or hardware configurations.

## Publishing a compiler release

After all three native builds have passed in a manual run, review the
redistribution notices and commit the release changes. From the repository
root, create and push a compiler version tag (not a `vscode-v` tag):

```sh
git tag -a v0.1.0 -m "Ultima 0.1.0"
git push origin v0.1.0
```

The **Ultima Compiler** workflow runs the entire native build matrix again
for that commit. Only after all three platforms pass does the release job
receive repository write permission. It validates the exact three artifacts
and their build-generated SHA-256 records, checks that the remote tag still
identifies the built commit, and creates a draft release. The draft is
published only after GitHub reports matching sizes and SHA-256 digests for
every uploaded asset. The public release contains the three platform archives
and `SHA256SUMS.txt`. Numeric versions are regular releases, while suffixed
versions such as `v0.1.0-rc.1` are prereleases and are not marked latest.
A failed publication may leave an unpublished draft; inspect it and resolve
the failure before retrying. The workflow never automatically overwrites or
deletes existing release assets. Manual workflow runs remain artifact-only.
The editor and Marketplace workflows are independent.

Users can download the compiler from the repository's Releases page. On
Linux use `sha256sum -c SHA256SUMS.txt` after downloading all archives; on
macOS use `shasum -a 256 -c SHA256SUMS.txt`. For a single download compare
its calculated digest against its line in the checksum file. In PowerShell
use `Get-FileHash -Algorithm SHA256 <archive>`. These checks detect corrupt
transfers; they are not an independent code-signing mechanism. Native system
SDK requirements still apply.
