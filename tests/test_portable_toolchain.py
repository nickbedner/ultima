#!/usr/bin/env python3
"""Native Linux driver relocation test, independent of LLVM development headers."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
CLANG = shutil.which('clang')


@unittest.skipUnless(sys.platform.startswith('linux') or sys.platform == 'darwin',
                     'requires a POSIX release host')
class NativeDriverDeclarationTests(unittest.TestCase):
    def test_posix_driver_declarations(self):
        # Check the real source against the host SDK before downloading LLVM.
        # Do not supply feature-test macros externally: the translation units
        # must select the proper API namespace themselves.
        self.assertIsNotNone(CLANG, 'Clang is required on native release hosts')
        for source in ('src/driver/compiler_pdb.c',
                       'src/driver/compiler_thinlto.c',
                       'src/driver/driver_build.c'):
            with self.subTest(source=source):
                result = subprocess.run([
                    CLANG, '-std=gnu2x', '-fsyntax-only',
                    '-Werror=implicit-function-declaration', '-Werror=int-conversion',
                    '-DULTIMA_PORTABLE_TOOLCHAIN=1', '-I' + str(ROOT / 'include'),
                    str(ROOT / source)], capture_output=True, text=True, timeout=60)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


@unittest.skipUnless(sys.platform.startswith('linux') and CLANG, 'requires Linux and Clang')
class PortableToolchainTests(unittest.TestCase):
    def test_relocated_driver(self):
        with tempfile.TemporaryDirectory(prefix='ultima portable ') as temp:
            work = Path(temp)
            install = work / 'initial installation'
            bin_dir = install / 'bin'
            runtime = install / 'lib/ultima'
            bin_dir.mkdir(parents=True)
            (runtime / 'src').mkdir(parents=True)
            (runtime / 'include').mkdir()
            for name in ('ultima_base.h', 'cpu_features.h'):
                shutil.copy2(ROOT / 'include' / name, runtime / 'include' / name)
            shutil.copy2(ROOT / 'src/runtime.c', runtime / 'src/runtime.c')
            subprocess.run([CLANG, '-c', str(runtime / 'src/runtime.c'), '-o',
                            str(runtime / 'ultima-runtime.obj')], check=True)
            subprocess.run([CLANG, '-std=gnu2x', '-I' + str(ROOT / 'include'),
                            '-DULTIMA_PORTABLE_TOOLCHAIN=1',
                            '-DULTIMA_COMPILER_PATH="/missing-build-machine/Ultima"',
                            '-DULTIMA_CLANG_PATH="/missing-build-machine/clang"',
                            '-DULTIMA_RUNTIME_PATH="/missing-build-machine/runtime.c"',
                            '-DULTIMA_RUNTIME_OBJECT_PATH="/missing-build-machine/runtime.obj"',
                            *(str(ROOT / p) for p in ('src/driver/driver_build.c',
                              'src/common/compiler_arena.c', 'src/driver/compiler_object_cache.c',
                              'src/driver/compiler_pdb.c')), '-ldl', '-o', str(bin_dir / 'UltimaBuild')], check=True)
            # A controlled compiler stand-in emits real native objects. The
            # builder and its runtime and linker selection are real code.
            worker = bin_dir / 'Ultima'
            worker.write_text('#!' + sys.executable + '\nimport sys, subprocess\n'
                              'from pathlib import Path\n'
                              'a=sys.argv[1:]\n'
                              'source=a[a.index("-o")-1]; out=a[a.index("-o")+1]\n'
                              'sys.exit(subprocess.call([str(Path(__file__).parent/"clang"),'
                              ' "-x", "c", "-c", source, "-o", out]))\n')
            worker.chmod(0o755)
            (bin_dir / 'clang').symlink_to(CLANG)
            moved = work / 'relocated distribution'
            install.rename(moved)
            project = work / 'unrelated project'
            project.mkdir()
            (project / 'main.ult').write_text('int main(void) { return 17; }\n')
            driver = moved / 'bin/UltimaBuild'
            env = dict(os.environ, PATH='/usr/bin:/bin')

            def build(*extra, success=True):
                p = subprocess.run([str(driver), *extra, '-o', 'game', 'main.ult'],
                                   cwd=project, env=env, capture_output=True, text=True, timeout=60)
                self.assertEqual(p.returncode == 0, success, p.stdout + p.stderr)
                return p

            build()
            self.assertEqual(subprocess.run([str(project / 'game')]).returncode, 17)
            build('--runtime-source')
            self.assertEqual(subprocess.run([str(project / 'game')]).returncode, 17)
            build('--compiler', str(moved / 'bin/Ultima'))
            previous = (project / 'game').read_bytes()
            obj = moved / 'lib/ultima/ultima-runtime.obj'
            obj.unlink()
            self.assertIn('Cannot open runtime', build(success=False).stderr)
            self.assertEqual((project / 'game').read_bytes(), previous)
            build('--runtime-source')
            self.assertEqual(subprocess.run([str(project / 'game')]).returncode, 17)


if __name__ == '__main__':
    unittest.main()
