#!/usr/bin/env python3
"""Archive safety, extraction, and smoke-gate contracts without LLVM headers."""
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch
import zipfile

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('package_compiler', ROOT/'tools/package_compiler.py')
pack = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pack)


class PackageTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='ultima archive tests ')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.bundle = self.root/'bundle'
        self.bundle.mkdir()

    def file(self, name, data=b'fixture', mode=0o644):
        path = self.bundle/name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        path.chmod(mode)
        return path

    def fixture(self):
        for name in ['LICENSE', 'lib/ultima/ultima-runtime.obj', 'lib/ultima/src/runtime.c',
                     'lib/ultima/include/ultima_base.h', 'lib/ultima/include/cpu_features.h',
                     'lib/ultima/lib/math.hult', 'lib/ultima/lib/vector_math.hult',
                     'share/doc/ultima/compiler-installation.md', 'lib/clang/23/include/stddef.h',
                     'share/licenses/llvm/LICENSE.txt',
                     'bin/LLVM-C.dll' if os.name == 'nt' else 'lib/libLLVM-C.so']:
            self.file(name)
        self.file('share/doc/ultima/hello.ult', (ROOT/'examples/release_hello.ult').read_bytes())
        for name in ['Ultima'+pack.SUFFIX, 'UltimaBuild'+pack.SUFFIX,
                     'clang'+pack.SUFFIX, pack.LINKER]:
            self.file('bin/'+name, mode=0o755)

    @unittest.skipIf(os.name == 'nt', 'static LLVM distribution is Unix-only')
    def test_static_llvm_bundle_layout(self):
        self.fixture()
        (self.bundle / 'lib/libLLVM-C.so').unlink()
        with self.assertRaisesRegex(ValueError, 'Missing LLVM shared library'):
            pack.require_bundle(pack.inventory(self.bundle))
        marker = self.file('share/doc/ultima/llvm-static.txt', b'wrong')
        with self.assertRaisesRegex(ValueError, 'Invalid static LLVM'):
            pack.require_bundle(pack.inventory(self.bundle))
        marker.write_bytes(b'Ultima links LLVM native components statically.\n')
        pack.require_bundle(pack.inventory(self.bundle))

    def test_both_formats_roundtrip(self):
        self.fixture()
        self.file('lib/space name.hult', b'a\0b\xff')
        files = pack.inventory(self.bundle)
        pack.require_bundle(files)
        for ext in ('.zip', '.tar.gz'):
            out = self.root/('archive'+ext)
            pack.write_archive(self.bundle, out, files)
            dest = self.root/('relocated'+ext)
            pack.extract_verified(out, dest, files)
            self.assertEqual(pack.inventory(dest), files)

    @unittest.skipUnless(os.name != 'nt' and shutil.which('clang'), 'requires native Unix Clang')
    def test_native_executable_archive_roundtrip(self):
        source = self.root/'probe.c'
        source.write_text('#include <stdio.h>\nint main(void){puts("42");return 0;}\n')
        program = self.bundle/'probe'
        subprocess.run([shutil.which('clang'), str(source), '-o', str(program)], check=True, timeout=60)
        files = pack.inventory(self.bundle)
        archive = self.root/'native.tar.gz'
        pack.write_archive(self.bundle, archive, files)
        dest = self.root/'moved native'
        pack.extract_verified(archive, dest, files)
        shutil.rmtree(self.bundle)
        result = subprocess.run([str(dest/'probe')], cwd=self.root, capture_output=True, text=True, timeout=20)
        self.assertEqual((result.returncode, result.stdout.strip()), (0, '42'))

    def test_archive_member_tampering(self):
        self.file('file', b'original')
        files = pack.inventory(self.bundle)
        out = self.root/'bad.zip'
        with zipfile.ZipFile(out, 'w') as archive:
            info = zipfile.ZipInfo('ultima/../escape')
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            archive.writestr(info, b'bad')
        with self.assertRaisesRegex(ValueError, 'Unexpected'):
            pack.extract_verified(out, self.root/'dest', files)
        self.assertFalse((self.root/'escape').exists())
        with zipfile.ZipFile(out, 'w') as archive:
            info.filename = 'ultima/file'
            archive.writestr(info, b'changed!')
        with self.assertRaisesRegex(ValueError, 'content mismatch'):
            pack.extract_verified(out, self.root/'dest2', files)

    def test_nonportable_names(self):
        for name in ('x/NUL.ult', 'COM1.txt', '../x', 'x\\y', 'x:foo', 'a. ', 'a//b'):
            with self.subTest(name=name), self.assertRaises(ValueError):
                pack.portable_name(name)
        self.assertEqual(pack.portable_name('lib/path with spaces.hult'), None)

    @unittest.skipIf(os.name == 'nt', 'Windows symlinks require special permission')
    def test_symlink_and_case_collision(self):
        self.file('A')
        link = self.bundle/'alias'
        link.symlink_to(self.bundle/'A')
        with self.assertRaisesRegex(ValueError, 'Symlink'):
            pack.inventory(self.bundle)
        link.unlink()
        self.file('a')
        if len(list(self.bundle.iterdir())) == 2:
            with self.assertRaisesRegex(ValueError, 'collision'):
                pack.inventory(self.bundle)

    def test_fail_closed_publication(self):
        self.fixture()
        output = self.root/'out'
        with patch.object(pack, 'smoke', side_effect=ValueError('wrong program output')):
            with self.assertRaisesRegex(ValueError, 'wrong program output'):
                pack.package(self.bundle, output, '0.1.0')
        self.assertEqual(list(output.iterdir()), [])
        original = pack.inventory(self.bundle)
        def smoke(bundle, work):
            self.assertNotEqual(bundle, self.bundle)
            self.assertEqual(pack.inventory(bundle), original)
            self.assertFalse(work.is_relative_to(self.bundle))
        with patch.object(pack, 'smoke', side_effect=smoke) as check:
            archive = pack.package(self.bundle, output, '0.1.0')
            check.assert_called_once()
            before = archive.read_bytes()
            with self.assertRaisesRegex(ValueError, 'already exists'):
                pack.package(self.bundle, output, '0.1.0')
            self.assertEqual(archive.read_bytes(), before)
        self.assertEqual(pack.inventory(self.bundle), original)

    def test_missing_component_and_invalid_version(self):
        self.fixture()
        (self.bundle/'lib/ultima/ultima-runtime.obj').unlink()
        with self.assertRaisesRegex(ValueError, 'runtime.obj'):
            pack.package(self.bundle, self.root/'out', '0.1.0')
        for version in ('v0.1.0', '../x', '01.1.0', '0.1', '0.1.0-'):
            with self.assertRaises(ValueError):
                pack.archive_name(version)

    def test_smoke_contract(self):
        self.fixture()
        work = self.root/'project'
        calls = []
        def run(cwd, env, *args, failure=False):
            calls.append((args, failure))
            self.assertEqual(cwd, work)
            if '-print-resource-dir' in args:
                return subprocess.CompletedProcess(args, 0, str(self.bundle/'lib/clang/23')+'\n', '')
            if '-o' in args:
                (cwd/args[args.index('-o')+1]).write_bytes(b'native fixture')
            if '--depfile' in args:
                (cwd/'single.d').write_text('single.obj: value.hult\n')
            stdout = 'Hello, world!\n' if Path(args[0]).name == 'hello'+pack.SUFFIX else '42\n'
            return subprocess.CompletedProcess(args, int(failure), stdout,
                'unknown identifier: missing_release_symbol' if failure else '')
        with patch.object(pack, 'run', side_effect=run):
            pack.smoke(self.bundle, work)
        self.assertEqual(len([args for args, failure in calls if failure]), 1)
        self.assertTrue(any('--runtime-source' in args for args, _ in calls))
        self.assertTrue(any('-j' in args for args, _ in calls))
        self.assertTrue(any('math.ult' in args for args, _ in calls))
        self.assertEqual((work/'lib/math.hult').read_bytes(), b'fixture')
        self.assertEqual((work/'hello.ult').read_bytes(), (ROOT/'examples/release_hello.ult').read_bytes())
        self.assertTrue(any('hello.ult' in args and '--check' in args for args, _ in calls))
        self.assertTrue(any(Path(args[0]).name == 'hello'+pack.SUFFIX for args, _ in calls))

    def test_missing_shipped_example_rejected(self):
        self.fixture()
        (self.bundle/'share/doc/ultima/hello.ult').unlink()
        with self.assertRaisesRegex(ValueError, 'hello.ult'):
            pack.package(self.bundle, self.root/'out', '0.1.0')

    def test_environment_sanitization(self):
        with patch.dict(os.environ, {'ULTIMA_TEST':'bad','LD_PRELOAD':'bad', 'DYLD_LIBRARY_PATH':'bad', 'INCLUDE':'sdk'}):
            env = pack.clean_environment()
        self.assertNotIn('ULTIMA_TEST', env)
        self.assertNotIn('LD_PRELOAD', env)
        self.assertNotIn('DYLD_LIBRARY_PATH', env)
        self.assertEqual(env['INCLUDE'], 'sdk')


if __name__ == '__main__':
    unittest.main()
