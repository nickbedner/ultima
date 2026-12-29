#!/usr/bin/env python3
"""Native dependency scanner and relocation tests (no LLVM headers required)."""
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('bundle_dependencies', ROOT / 'tools/bundle_compiler_dependencies.py')
bundler = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bundler)


class DependencyTests(unittest.TestCase):
    def test_llvm_name_and_system_policy(self):
        for name in ('LLVM-C.dll', 'libLLVM.so.23', 'libclang-cpp.so.23', 'libLTO.dylib'):
            self.assertTrue(bundler.llvm_name(name))
        self.assertFalse(bundler.llvm_name('libc.so.6'))
        self.assertFalse(bundler.system_library(Path('/usr/lib/libLLVM.so.23')))
        if sys.platform.startswith('linux'):
            self.assertTrue(bundler.system_library(Path('/usr/lib/x86_64-linux-gnu/libc.so.6')))
            self.assertFalse(bundler.system_library(Path('/usr/lib/llvm-23/lib/libRemarks.so')))

    def test_collision_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            a, b = (Path(temp) / name for name in ('a', 'b'))
            a.write_bytes(b'one'); b.write_bytes(b'two')
            with self.assertRaisesRegex(ValueError, 'Conflicting'):
                bundler.copy_file(a, b)
            self.assertEqual(b.read_bytes(), b'two')

    def test_metadata_validation(self):
        with tempfile.TemporaryDirectory() as temp:
            build = Path(temp)
            (build / 'ultima-distribution-Release.txt').write_text('invalid\n')
            with self.assertRaisesRegex(ValueError, 'metadata'):
                bundler.metadata(build, 'Release')

    @unittest.skipUnless(sys.platform.startswith('linux') and all(shutil.which(t) for t in
        ('cmake', 'clang', 'ld.lld', 'readelf', 'objdump')), 'requires native Linux Clang/LLD tools')
    def test_native_bundle_and_relocate(self):
        self.check_native_bundle(False)
        self.check_native_bundle(True)

    def check_native_bundle(self, static):
        # Real Clang/LLD and native shared objects. The compiler stand-ins do
        # not require LLVM development headers; production smoke tests are separate.
        clang = Path(shutil.which('clang')).absolute()
        if not (clang.parent / 'ld.lld').is_file():
            self.skipTest('Clang and LLD must be in the same directory')
        import re
        major = re.search(r'clang version (\d+)', bundler.run(clang, '--version')).group(1)
        if not re.search(r'LLD ' + major + r'\.', bundler.run(clang.parent / 'ld.lld', '--version')):
            self.skipTest('Clang and LLD versions must match')
        with tempfile.TemporaryDirectory(prefix='ultima native bundle ') as temp:
            work = Path(temp)
            source, build, stage, output = (work / n for n in ('source', 'build', 'stage', 'bundle'))
            source.mkdir()
            (source / 'dep.c').write_text('int dep(void) {return 41;}\n')
            (source / 'llvm.c').write_text('extern int dep(void); int llvm(void) {return dep()+1;}\n')
            (source / 'main.c').write_text('extern int llvm(void); int main(void) {return llvm();}\n')
            (source / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.21)
project(BundleFixture LANGUAGES C)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/native-libs")
add_library(ultima_fixture_dependency SHARED dep.c)
add_library(LLVM-C SHARED llvm.c)
target_link_libraries(LLVM-C PRIVATE ultima_fixture_dependency)
set_target_properties(LLVM-C PROPERTIES BUILD_RPATH_USE_ORIGIN TRUE SOVERSION 1)
add_executable(Ultima main.c)
add_executable(UltimaBuild main.c)
target_link_libraries(Ultima PRIVATE LLVM-C)
target_link_libraries(UltimaBuild PRIVATE LLVM-C)
set(LLVM_TOOLS_BINARY_DIR "${FIXTURE_CLANG_DIR}")
set(LLVM_PACKAGE_VERSION "${FIXTURE_LLVM_VERSION}.0.0")
set(ultima_runtime_object "${CMAKE_BINARY_DIR}/ultima-runtime.obj")
file(WRITE "${ultima_runtime_object}" "fixture runtime")
include("${ULTIMA_SOURCE}/cmake/UltimaInstall.cmake")
include("${ULTIMA_SOURCE}/cmake/UltimaDistribution.cmake")
''')
            if static:
                cmake = source / 'CMakeLists.txt'
                cmake.write_text(cmake.read_text().replace('add_library(LLVM-C SHARED llvm.c)',
                    'add_library(LLVMCore STATIC llvm.c)\nset(ultima_llvm_static TRUE)').replace('LLVM-C', 'LLVMCore')
                    .replace('set_target_properties(LLVMCore PROPERTIES BUILD_RPATH_USE_ORIGIN TRUE SOVERSION 1)',
                             'set_target_properties(LLVMCore PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/native-libs")'))
            bundler.run('cmake', '-S', source, '-B', build, '-DCMAKE_BUILD_TYPE=Release',
                        '-DCMAKE_C_COMPILER=' + str(clang), '-DULTIMA_SOURCE=' + str(ROOT),
                        '-DFIXTURE_CLANG_DIR=' + str(clang.parent), '-DFIXTURE_LLVM_VERSION=' + major)
            bundler.run('cmake', '--build', build)
            bundler.run('cmake', '--install', build, '--prefix', stage, '--component', 'UltimaToolchain')
            notice = work / 'fixture-license.txt'; notice.write_text('Test fixture notice\n')
            with self.assertRaisesRegex(ValueError, 'license'):
                bundler.bundle(build, 'Release', stage, output, [])
            self.assertFalse(output.exists())
            self.assertFalse((stage / 'bin/clang').exists())
            # Verify failure on a missing transitive dependency, not just on a missing input.
            dep = build / 'native-libs/libultima_fixture_dependency.so'
            hidden = dep.with_suffix('.hidden'); dep.rename(hidden)
            try:
                with self.assertRaisesRegex(ValueError, 'Unresolved dependencies'):
                    bundler.bundle(build, 'Release', stage, output, [notice])
                self.assertFalse(output.exists())
            finally:
                hidden.rename(dep)
            bundler.bundle(build, 'Release', stage, output, [notice])
            self.assertFalse((stage / 'bin/clang').exists())
            self.assertEqual((output / 'share/licenses/llvm/1-fixture-license.txt').read_bytes(), notice.read_bytes())
            self.assertEqual((output / 'lib/libLLVM-C.so.1').is_file(), not static)
            self.assertFalse(list((output / 'lib').glob('libLLVM*.a')))
            self.assertEqual((output / 'share/doc/ultima/llvm-static.txt').is_file(), static)
            self.assertTrue((output / 'lib/libultima_fixture_dependency.so').is_file())
            moved = work / 'different installation'; output.rename(moved)
            shutil.rmtree(build)
            for name in ('Ultima', 'UltimaBuild'):
                self.assertEqual(subprocess.run([str(moved / 'bin' / name)], cwd=source,
                                                timeout=10).returncode, 42)
            # Use the real packaged driver, resource headers and LLD to link.
            (source / 'program.c').write_text('#include <stddef.h>\nint main(void) {return sizeof(size_t)>0?0:1;}\n')
            program = source / 'program'
            bundler.run(moved / 'bin/clang', '-fuse-ld=lld', source / 'program.c', '-o', program)
            self.assertEqual(subprocess.run([str(program)], timeout=10).returncode, 0)


if __name__ == '__main__':
    unittest.main()
