"""Exercise real CMake graphs with a native-object compiler test double.

Set ULTIMA_TEST_COMPILER to a real compiler to also run the native ABI smoke test.
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import unittest

MODULE = Path(__file__).resolve().parents[1] / 'cmake/Ultima.cmake'
NATIVE = os.environ.get('ULTIMA_TEST_COMPILER')
TOOLS = os.name != 'nt' and all(shutil.which(x) for x in ('cmake', 'ninja', 'cc', 'python3'))


@unittest.skipUnless(TOOLS, 'Requires POSIX, CMake 3.21+, Ninja and C compiler')
class CMakeModuleTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='ultima module ')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name).resolve()
        self.src = self.root / 'src'
        self.src.mkdir()
        self.build = self.root / 'build'
        self.compiler = self.src / 'fake compiler'
        self.compiler.write_text('''#!/usr/bin/env python3
import os, pathlib, subprocess, sys
args = sys.argv[1:]
src = pathlib.Path(args[args.index('-c')+1])
obj = pathlib.Path(args[args.index('-o')+1])
dep = pathlib.Path(args[args.index('--depfile')+1])
with (pathlib.Path(__file__).parent / 'calls').open('a') as log:
    log.write(src.parent.name + '/' + src.name + ' ' + ' '.join(a for a in args if a in ('-g','-O0','-O3','-Odev','-Os')) + '\\n')
if 'FAIL' in src.read_text():
    obj.write_bytes(b'partial')
    sys.exit(1)
if 'MISSING_DEPFILE' in src.read_text():
    obj.write_bytes(b'partial')
    sys.exit(0)
sys.exit(subprocess.call(['cc','-x','c','-fPIC','-c',str(src),'-o',str(obj),'-MMD','-MF',str(dep),'-MQ',str(obj)]))
''')
        self.compiler.chmod(0o755)
        self.write('a/math.ult', '#include "../value.hult"\nint one(void){return VALUE;}\n')
        self.write('b/math.ult', 'int two(void){return 2;}\n')
        self.write('value.hult', '#define VALUE 1\n')
        self.write('main.c', 'int one(void); int two(void); int runtime(void); int main(void){return one()+two()+runtime();}\n')
        self.write('runtime.c', 'int runtime(void){return 3;}\n')
        self.project('''ultima_add_library(game_code SOURCES a/math.ult)
ultima_target_sources(game_code SOURCES b/math.ult)
ultima_add_runtime(rt SOURCE runtime.c)
target_link_libraries(game_code PUBLIC rt)
add_executable(game main.c)
target_link_libraries(game PRIVATE game_code)
''')

    def write(self, rel, content):
        p = self.src / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(content)

    def project(self, body, langs='C'):
        self.write('CMakeLists.txt', f'''cmake_minimum_required(VERSION 3.21)
project(Fixture LANGUAGES {langs})
include("{MODULE.as_posix()}")
set(ULTIMA_COMPILER "{self.compiler.as_posix()}")
{body}
''')

    def call(self, *args, ok=True):
        r = subprocess.run(args, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=45)
        if ok:
            self.assertEqual(r.returncode, 0, r.stdout)
        else:
            self.assertNotEqual(r.returncode, 0, r.stdout)
        return r.stdout

    def configure(self, generator='Ninja', *args, ok=True):
        return self.call('cmake','-S',str(self.src),'-B',str(self.build),'-G',generator,*args,ok=ok)

    def compile(self, *args, ok=True):
        return self.call('cmake','--build',str(self.build),'--parallel','2',*args,ok=ok)

    def calls(self):
        p = self.src / 'calls'
        return p.read_text().splitlines() if p.exists() else []

    def run_game(self, expected, config=''):
        self.assertEqual(subprocess.run([str(self.build / config / 'game')],timeout=10).returncode, expected)

    def test_ninja_incremental_and_static_library(self):
        self.configure('Ninja','-DCMAKE_BUILD_TYPE=Debug')
        self.compile(); self.run_game(6)
        self.assertCountEqual(self.calls(), ['a/math.ult -O0 -g','b/math.ult -O0 -g'])
        self.compile(); self.assertEqual(len(self.calls()),2)
        time.sleep(0.05)
        self.write('value.hult','#define VALUE 4\n')
        self.compile(); self.run_game(9)
        self.assertEqual(self.calls()[-1], 'a/math.ult -O0 -g')
        self.assertEqual(len(self.calls()),3)
        time.sleep(0.05); self.compiler.touch()
        self.compile(); self.assertEqual(len(self.calls()),5)
        self.assertEqual(len(list((self.build/'ultima-objects'/'Debug').glob('*.obj'))),2)

    def makefiles_diagnostics(self, output):
        lines = [output, self.call('cmake', '--version'),
                 self.call('make', '--version'), 'Compiler calls: ' + repr(self.calls())]
        for p in sorted(self.build.rglob('*')):
            if p.is_file() and (p.name in ('compiler_depend.make', 'DependInfo.cmake')
                                or p.name.endswith('.obj.d')):
                lines.append(str(p.relative_to(self.build)) + ':\n' + p.read_text(errors='replace'))
            if p.is_file() and (p.suffix in ('.obj', '.a') or p.name == 'game'):
                lines.append(str(p.relative_to(self.build)) + ' mtime_ns=' + str(p.stat().st_mtime_ns))
        lines.append('Header mtime_ns=' + str((self.src / 'value.hult').stat().st_mtime_ns))
        return '\n'.join(lines)

    def check_makefiles_rebuild(self, nested=False):
        if not shutil.which('make'):
            self.skipTest('make unavailable')
        if nested:
            self.write('sub/CMakeLists.txt', """ultima_add_library(game_code SOURCES ../a/math.ult)
ultima_target_sources(game_code SOURCES ../b/math.ult)
ultima_add_runtime(rt SOURCE ../runtime.c)
target_link_libraries(game_code PUBLIC rt)
""")
            self.project("""add_subdirectory(sub)
add_executable(game main.c)
target_link_libraries(game PRIVATE game_code)
""")
        self.configure('Unix Makefiles','-DCMAKE_BUILD_TYPE=Release')
        self.compile(); self.run_game(6)
        self.compile(); self.assertEqual(len(self.calls()),2)
        depfiles = sorted(self.build.rglob('*.obj.d'))
        self.assertEqual(len(depfiles), 2)
        for depfile in depfiles:
            text = depfile.read_text()
            self.assertTrue(text.startswith('ultima-objects/Release/'), text)
        # Old Make implementations may compare whole-second timestamps. Wait
        # until after both compilation and the previous archive/executable link.
        previous = max([time.time_ns(), *(p.stat().st_mtime_ns for p in self.build.rglob('*') if p.is_file())])
        deadline = time.monotonic() + 5
        while time.time_ns() // 1_000_000_000 <= previous // 1_000_000_000:
            self.assertLess(time.monotonic(), deadline, 'Clock did not advance')
            time.sleep(0.05)
        self.write('value.hult','#define VALUE 6\n')
        output = self.compile('--verbose')
        result = subprocess.run([str(self.build / 'game')], timeout=10).returncode
        if result != 11 or len(self.calls()) != 3 or self.calls()[-1] != 'a/math.ult -O3':
            self.fail('Expected only a/math.ult to rebuild and game to return 11; got '
                      + str(result) + '\n' + self.makefiles_diagnostics(output))
        self.compile(); self.assertEqual(len(self.calls()),3)

    def test_makefiles_header_rebuild(self):
        self.check_makefiles_rebuild()

    def test_makefiles_subdirectory_header_rebuild(self):
        self.check_makefiles_rebuild(nested=True)

    def test_multi_config_objects_are_independent(self):
        self.configure('Ninja Multi-Config')
        self.compile('--config','Debug'); self.run_game(6,'Debug')
        self.compile('--config','Release'); self.run_game(6,'Release')
        self.compile('--config','Debug'); self.assertEqual(len(self.calls()),4)
        for config in ('Debug','Release'):
            self.assertEqual(len(list((self.build/'ultima-objects'/config).glob('*.obj'))),2)
        self.assertIn('a/math.ult -O3',self.calls())

    def test_partial_output_and_missing_depfile_removed(self):
        self.configure(); self.compile()
        for marker in ('FAIL','MISSING_DEPFILE'):
            time.sleep(0.05); self.write('a/math.ult',marker)
            self.assertIn('Ultima compilation failed',self.compile(ok=False))
            self.assertEqual(len(list((self.build/'ultima-objects').rglob('*.obj'))),1)
        self.write('a/math.ult','int one(void){return 7;}\n')
        self.compile(); self.run_game(12)

    def test_direct_cpp_target_and_prebuilt_runtime(self):
        if not shutil.which('c++'):
            self.skipTest('C++ unavailable')
        self.call('cc','-c',str(self.src/'runtime.c'),'-o',str(self.src/'runtime.obj'))
        self.write('main.cpp','extern "C" int one(); extern "C" int runtime(); int main(){return one()+runtime();}\n')
        self.project('''add_executable(game main.cpp)
ultima_target_sources(game SOURCES a/math.ult)
ultima_add_runtime(rt OBJECT runtime.obj)
target_link_libraries(game PRIVATE rt)
''','CXX')
        self.configure(); self.compile(); self.run_game(4)

    def test_runtime_cache_defaults_and_explicit_override(self):
        self.call('cc','-c',str(self.src/'runtime.c'),'-o',str(self.src/'runtime.obj'))
        self.project('''set(ULTIMA_RUNTIME_OBJECT "${CMAKE_CURRENT_SOURCE_DIR}/runtime.obj")
ultima_add_library(game_code SOURCES a/math.ult b/math.ult)
ultima_add_runtime(rt)
target_link_libraries(game_code PUBLIC rt)
add_executable(game main.c)
target_link_libraries(game PRIVATE game_code)
''')
        self.configure(); self.compile(); self.run_game(6)
        self.project('''set(ULTIMA_RUNTIME_OBJECT "does-not-exist.obj")
ultima_add_library(game_code SOURCES a/math.ult b/math.ult)
ultima_add_runtime(rt SOURCE runtime.c)
target_link_libraries(game_code PUBLIC rt)
add_executable(game main.c)
target_link_libraries(game PRIVATE game_code)
''')
        self.configure(); self.compile(); self.run_game(6)

    def test_swift_target_with_c_bridge(self):
        if not shutil.which('swiftc'):
            self.skipTest('Swift unavailable')
        self.write('bridge/bridge.h','int one(void);\n')
        self.write('bridge/module.modulemap','module UltimaBridge { header "bridge.h" export * }\n')
        self.write('main.swift','import UltimaBridge\nprecondition(one() == 1)\n')
        self.project('''ultima_add_library(game_code SOURCES a/math.ult)
add_executable(game main.swift)
target_link_libraries(game PRIVATE game_code)
target_compile_options(game PRIVATE "-I${CMAKE_CURRENT_SOURCE_DIR}/bridge")
''','C Swift')
        self.configure(); self.compile(); self.run_game(0)

    def test_imported_compiler_target_and_extra_dependency(self):
        self.write('extra.txt','first')
        self.write('main.c','int one(void); int main(void){return one();}\n')
        self.project('''add_executable(compiler IMPORTED)
set_target_properties(compiler PROPERTIES IMPORTED_LOCATION "${ULTIMA_COMPILER}")
add_executable(game main.c)
ultima_target_sources(game COMPILER compiler SOURCES a/math.ult DEPENDS extra.txt)
''')
        self.configure(); self.compile(); self.run_game(1)
        self.compile(); self.assertEqual(len(self.calls()),1)
        time.sleep(0.05); self.write('extra.txt','second')
        self.compile(); self.assertEqual(len(self.calls()),2)

    def test_path_discovery(self):
        self.write('main.c','int one(void); int main(void){return one();}\n')
        self.compiler.rename(self.src / 'Ultima')
        self.project('unset(ULTIMA_COMPILER)\nadd_executable(game main.c)\nultima_target_sources(game SOURCES a/math.ult)')
        from unittest.mock import patch
        with patch.dict(os.environ, PATH=str(self.src)+os.pathsep+os.environ['PATH']):
            self.configure(); self.compile(); self.run_game(1)

    def test_duplicate_and_header_refused(self):
        self.project('add_executable(game main.c)\nultima_target_sources(game SOURCES a/math.ult ./a/math.ult)')
        self.assertIn('Duplicate Ultima translation unit',self.configure(ok=False))
        self.project('add_executable(game main.c)\nultima_target_sources(game SOURCES value.hult)')
        self.assertIn('must end in .ult',self.configure(ok=False))

    @unittest.skipUnless(NATIVE, 'Set ULTIMA_TEST_COMPILER for real compiler ABI test')
    def test_native_compiler(self):
        self.compiler = Path(NATIVE).resolve()
        self.write('math.ult','extern i32 c_double(i32 x);\ni32 square(i32 x) { print(x); return c_double(x*x); }\n')
        self.write('main.c','int square(int); int c_double(int x){return x*2;} int main(void){return square(3)==18?0:1;}\n')
        runtime = MODULE.parents[3] / 'src/runtime.c'
        self.project(f'''add_executable(game main.c)
ultima_target_sources(game SOURCES math.ult)
ultima_add_runtime(rt SOURCE "{runtime.as_posix()}")
target_link_libraries(game PRIVATE rt)
''')
        self.configure(); self.compile(); self.run_game(0)


if __name__ == '__main__':
    unittest.main()
