#!/usr/bin/env python3
"""Exercise the actual CMake install rules without needing LLVM development headers."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
CMAKE = shutil.which('cmake')


@unittest.skipUnless(CMAKE, 'requires CMake and a native C compiler')
class CompilerInstallationTests(unittest.TestCase):
    def test_install_and_relocate(self):
        with tempfile.TemporaryDirectory(prefix='ultima install ') as temp:
            work = Path(temp)
            source = work / 'fixture source'
            source.mkdir()
            build = work / 'fixture build'
            stage = work / 'initial stage'
            moved = work / 'moved installation'
            (source / 'main.c').write_text('int main(void) { return 0; }\n')
            # These stand-in targets exercise the real installation module;
            # full compiler and runtime execution are separate native tests.
            (source / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.16)
project(InstallFixture LANGUAGES C)
add_executable(Ultima main.c)
add_executable(UltimaBuild main.c)
set(ultima_runtime_object "${CMAKE_CURRENT_BINARY_DIR}/ultima-runtime.obj")
file(WRITE "${ultima_runtime_object}" "fixture-runtime-object")
include("${ULTIMA_SOURCE}/cmake/UltimaInstall.cmake")
''')

            def run(*args):
                result = subprocess.run([CMAKE, *map(str, args)], capture_output=True,
                                        text=True, timeout=120)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

            run('-S', source, '-B', build, '-DCMAKE_BUILD_TYPE=Release',
                '-DULTIMA_SOURCE=' + ROOT.as_posix())
            run('--build', build, '--config', 'Release')
            run('--install', build, '--config', 'Release', '--prefix', stage,
                '--component', 'UltimaToolchain')
            stage.rename(moved)
            suffix = '.exe' if os.name == 'nt' else ''
            runtime = moved / 'lib/ultima'
            expected = {
                'LICENSE': ROOT / 'LICENSE',
                'share/doc/ultima/compiler-installation.md': ROOT / 'docs/compiler-installation.md',
                'share/doc/ultima/hello.ult': ROOT / 'examples/release_hello.ult',
                'lib/ultima/ultima-runtime.obj': build / 'ultima-runtime.obj',
                'lib/ultima/src/runtime.c': ROOT / 'src/runtime.c',
                'lib/ultima/include/ultima_base.h': ROOT / 'include/ultima_base.h',
                'lib/ultima/include/cpu_features.h': ROOT / 'include/cpu_features.h',
            }
            for path in (ROOT / 'lib').iterdir():
                if path.is_file() and path.suffix in ('.hult', '.h', '.c'):
                    expected['lib/ultima/lib/' + path.name] = path
            for name, original in expected.items():
                self.assertEqual((moved / name).read_bytes(), original.read_bytes(), name)
            binaries = {'bin/' + name + suffix for name in ('Ultima', 'UltimaBuild')}
            self.assertEqual({p.relative_to(moved).as_posix() for p in moved.rglob('*') if p.is_file()},
                             set(expected) | binaries)
            for name in binaries:
                self.assertEqual(subprocess.run([str(moved / name)], cwd=source,
                                                timeout=10).returncode, 0)
            # Installed runtime-source includes must still reach their headers.
            self.assertTrue((runtime / 'src/../include/ultima_base.h').is_file())


if __name__ == '__main__':
    unittest.main()
