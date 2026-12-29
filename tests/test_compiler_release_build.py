#!/usr/bin/env python3
"""Check release orchestration without downloading the LLVM SDK."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import build_compiler_release as release


class ReleaseBuildTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='ultima release build ')
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.prefix = self.root / 'sdk'
        self.target = release.package_compiler.native_target()
        self.work = self.root / 'new release'
        self.version = '0.1.0-dev'
        self.config = self.prefix / 'lib/cmake/llvm/LLVMConfig.cmake'
        self.clang = self.prefix / 'bin' / ('clang' + release.package_compiler.SUFFIX)
        self.library = self.prefix / 'lib' / 'fixture-library'
        for path in (self.config, self.clang, self.library, self.prefix / 'include/llvm-c/Core.h',
                     self.prefix / 'bin' / release.package_compiler.LINKER):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b'fixture')
        if os.name == 'nt':
            (self.prefix / 'bin/llvm-objdump.exe').write_bytes(b'fixture')
        (self.prefix / 'LICENSE.TXT').write_text('Apache License with LLVM Exceptions\n')

    @staticmethod
    def fixture_license():
        # Synthetic transport fixture, not an actual redistribution license.
        return (b'The LLVM Project is under the Apache License v2.0 with LLVM Exceptions\n'
                b'END OF TERMS AND CONDITIONS\nLLVM Exceptions to the Apache 2.0 License\n'
                b'Legacy LLVM License\nUniversity of Illinois/NCSA\n' + b'x' * 8100)

    def test_upstream_licenses_use_exact_source_revision(self):
        self.work.mkdir()
        requests = []
        def download(*args, **kwargs):
            requests.append(args)
            Path(args[args.index('--output') + 1]).write_bytes(self.fixture_license())
        with patch.object(release, 'run', side_effect=download):
            notices = release.upstream_licenses(self.work)
        self.assertEqual(len(notices), len(release.LLVM_LICENSE_COMPONENTS))
        for component, path, args in zip(release.LLVM_LICENSE_COMPONENTS, notices, requests):
            self.assertEqual(path.name, component + '-LICENSE.TXT')
            self.assertEqual(args[-1], 'https://raw.githubusercontent.com/llvm/llvm-project/'
                             + release.LLVM_SOURCE_COMMIT + '/' + component + '/LICENSE.TXT')
            self.assertEqual(path.read_bytes(), self.fixture_license())
            self.assertIn('=https', args)

    def test_automatic_sdk_without_main_license_keeps_notices(self):
        (self.prefix / 'LICENSE.TXT').unlink()
        notice = self.prefix / 'lib/clang/23/share/NOTICE.txt'
        notice.parent.mkdir(parents=True)
        notice.write_text('Additional SDK notice')
        extra = self.root / 'extra-NOTICE.txt'; extra.write_text('Additional explicit notice')
        calls = []
        def run(*args, **kw):
            if args[0] == 'curl':
                Path(args[args.index('--output') + 1]).write_bytes(self.fixture_license())
                return
            self.fake_run(calls)(*args, **kw)
        with patch.object(release, 'provision', return_value=self.prefix / '..' / self.prefix.name), \
                patch.object(release, 'run', side_effect=run), patch.dict(os.environ, {'SDKROOT': 'native-sdk'}):
            result = release.build_release(self.target, self.version, self.work, licenses=[extra])
        self.assertTrue(result.is_file())
        command = calls[5][0]
        licenses = [command[i+1] for i, arg in enumerate(command) if arg == '--license']
        self.assertIn(str(notice.resolve()), licenses)
        self.assertIn(str(extra.resolve()), licenses)
        self.assertEqual(len(licenses), len(release.LLVM_LICENSE_COMPONENTS) + 2)

    def test_bad_license_download_blocks_build(self):
        (self.prefix / 'LICENSE.TXT').unlink()
        for fail in (False, True):
            def run(*args, **kw):
                self.assertEqual(args[0], 'curl', 'Must not configure after notice failure')
                if fail:
                    raise subprocess.CalledProcessError(1, args)
                Path(args[args.index('--output') + 1]).write_bytes(b'<html>Not found</html>')
            with patch.object(release, 'provision', return_value=self.prefix), \
                    patch.object(release, 'run', side_effect=run):
                with self.assertRaises((ValueError, subprocess.CalledProcessError)):
                    release.build_release(self.target, self.version, self.work)
            self.assertFalse((self.work / 'build').exists())
            self.assertFalse((self.work / 'dist').exists())
            shutil.rmtree(self.work)

    def test_local_sdk_explicit_notice_stays_offline(self):
        (self.prefix / 'LICENSE.TXT').unlink()
        notice = self.root / 'local-LICENSE.txt'; notice.write_text('Local SDK notice')
        calls = []
        with patch.object(release, 'run', side_effect=self.fake_run(calls)), \
                patch.object(release, 'upstream_licenses', side_effect=AssertionError('unexpected download')), \
                patch.dict(os.environ, {'SDKROOT': 'native-sdk'}):
            result = release.build_release(self.target, self.version, self.work, self.prefix, [notice])
        self.assertTrue(result.is_file())
        self.assertIn(str(notice.resolve()), calls[5][0])

    def test_pins_and_digest(self):
        self.assertEqual(set(release.LLVM_ARCHIVES), {'windows-x64', 'linux-x64', 'macos-arm64'})
        for name, digest in release.LLVM_ARCHIVES.values():
            self.assertIn(release.LLVM_VERSION, name)
            self.assertRegex(digest, r'^[0-9a-f]{64}$')
        file = self.root / 'download'
        file.write_bytes(b'good')
        expected = hashlib.sha256(b'good').hexdigest()
        release.check_digest(file, expected)
        file.write_bytes(b'bad')
        with self.assertRaisesRegex(ValueError, 'SHA-256 mismatch'):
            release.check_digest(file, expected)

    def test_never_unpack_bad_download(self):
        target = 'linux-x64'
        work = self.root / 'download work'; work.mkdir()
        calls = []
        def run(*args, **kw):
            calls.append(args)
            Path(args[args.index('--output') + 1]).write_bytes(b'corrupt')
        with patch.object(release, 'run', side_effect=run):
            with self.assertRaisesRegex(ValueError, 'SHA-256 mismatch'):
                release.provision(target, work)
        self.assertEqual(len(calls), 1)
        self.assertFalse((work / 'llvm-sdk').exists())

    def test_sdk_and_notices(self):
        self.assertEqual(release.find_llvm(self.root), self.prefix.resolve())
        self.assertEqual(release.find_llvm(self.prefix), self.prefix.resolve())
        self.assertEqual(release.require_sdk(self.prefix), (self.config, self.clang))
        self.assertEqual(release.license_files(self.prefix), [self.prefix / 'LICENSE.TXT'])
        (self.prefix / 'LICENSE.TXT').unlink()
        with self.assertRaisesRegex(ValueError, 'No LLVM redistribution license'):
            release.license_files(self.prefix)
        self.clang.unlink()
        with self.assertRaisesRegex(ValueError, 'Missing LLVM development SDK component'):
            release.require_sdk(self.prefix)
        self.config.unlink()
        with self.assertRaisesRegex(ValueError, 'Expected one LLVM development archive'):
            release.find_llvm(self.root)

    def test_invalid_input_does_not_create_work(self):
        for target, version in [('wrong', self.version), (self.target, '../bad')]:
            with self.assertRaises(ValueError):
                release.build_release(target, version, self.work, self.prefix)
            self.assertFalse(self.work.exists())
        self.work.mkdir()
        with self.assertRaisesRegex(ValueError, 'must not exist'):
            release.build_release(self.target, self.version, self.work, self.prefix)

    def fake_run(self, calls, fail=False, escaped=False):
        def run(*args, env=None):
            calls.append((list(map(str, args)), env.copy()))
            if '-S' in args:
                build = Path(args[args.index('-B') + 1]); build.mkdir()
                library = self.root / 'outside' if escaped else self.library
                lines = ['compiler', 'builder', str(self.clang), str(library),
                         str(self.clang.parent), release.LLVM_VERSION]
                (build / 'ultima-distribution-Release.txt').write_text('\n'.join(lines) + '\n')
            if str(ROOT / 'tools/package_compiler.py') in map(str, args):
                if fail:
                    raise subprocess.CalledProcessError(1, args)
                dist = Path(args[args.index('--output-dir') + 1]); dist.mkdir()
                (dist / release.package_compiler.archive_name(self.version)).write_bytes(b'archive fixture')
        return run

    def test_build_install_bundle_archive_order(self):
        calls = []
        with patch.object(release, 'run', side_effect=self.fake_run(calls)), patch.dict(os.environ, {'ULTIMA_TEST': 'bad', 'SDKROOT': 'native-sdk'}):
            artifact = release.build_release(self.target, self.version, self.work, self.prefix)
        self.assertEqual(len(calls), 7)
        self.assertIn('-DULTIMA_PORTABLE_TOOLCHAIN=ON', calls[2][0])
        self.assertIn('-DLLVM_DIR=' + self.config.parent.resolve().as_posix(), calls[2][0])
        self.assertEqual(calls[3][0][-2:], ['Ultima', 'UltimaBuild'])
        self.assertIn('UltimaToolchain', calls[4][0])
        self.assertIn('bundle_compiler_dependencies.py', calls[5][0][1])
        self.assertIn('package_compiler.py', calls[6][0][1])
        self.assertNotIn('ULTIMA_TEST', calls[6][1])
        self.assertEqual(calls[6][1]['SDKROOT'], 'native-sdk')
        self.assertNotEqual(calls[5][1]['PATH'], calls[6][1]['PATH'])
        self.assertEqual(artifact.parent, self.work / 'dist')
        self.assertTrue(artifact.is_file())

    def test_failure_never_returns_artifact(self):
        for fail, escaped in [(True, False), (False, True)]:
            calls = []
            with patch.object(release, 'run', side_effect=self.fake_run(calls, fail, escaped)), patch.dict(os.environ, {'SDKROOT': 'native-sdk'}):
                with self.assertRaises((ValueError, subprocess.CalledProcessError)):
                    release.build_release(self.target, self.version, self.work, self.prefix)
            self.assertFalse((self.work / 'dist').exists())
            if escaped:
                self.assertEqual(len(calls), 5)
            shutil.rmtree(self.work)

    @unittest.skipUnless(os.name != 'nt' and shutil.which('cmake') and shutil.which('ninja') and shutil.which('clang'),
                         'requires Unix CMake, Ninja and Clang')
    def test_unix_shared_llvm_cmake_target(self):
        # Exercise the actual production CMake configuration using a stand-in
        # exported LLVM target. This is configuration-only, not native linking.
        self.config.write_text('set(LLVM_PACKAGE_VERSION 23.1.4)\n'
                               'add_library(LLVM SHARED IMPORTED)\n'
                               'set_target_properties(LLVM PROPERTIES IMPORTED_LOCATION "' + self.library.as_posix() + '")\n')
        command = ['cmake', '-S', str(ROOT), '-B', str(self.work), '-G', 'Ninja',
                   '-DCMAKE_C_COMPILER=' + shutil.which('clang'), '-DCMAKE_BUILD_TYPE=Release',
                   '-DBUILD_TESTING=OFF', '-DULTIMA_PORTABLE_TOOLCHAIN=ON', '-DLLVM_DIR=' + self.config.parent.as_posix()]
        result = subprocess.run(command, capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        lines = (self.work / 'ultima-distribution-Release.txt').read_text().splitlines()
        self.assertEqual(Path(lines[3]), self.library)
        # A monolithic static target alone does not establish a usable component SDK.
        self.config.write_text(self.config.read_text().replace('SHARED IMPORTED', 'STATIC IMPORTED'))
        result = subprocess.run(command, capture_output=True, text=True, timeout=60)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('shared LLVM', result.stdout + result.stderr)

    @unittest.skipUnless(os.name != 'nt' and all(shutil.which(t) for t in ('cmake', 'ninja', 'clang', 'clang++')),
                         'requires Unix CMake, Ninja and Clang C++ driver')
    def test_unix_static_llvm_cmake_components(self):
        archive = self.prefix / 'lib/libLLVMCore.a'
        archive.write_bytes(b'fixture')
        self.config.write_text('set(LLVM_PACKAGE_VERSION 23.1.4)\n'
                               'add_library(LLVMCore STATIC IMPORTED)\n'
                               'set_target_properties(LLVMCore PROPERTIES IMPORTED_LOCATION "' + archive.as_posix() + '")\n'
                               'function(llvm_map_components_to_libnames result)\n'
                               '  set(${result} LLVMCore PARENT_SCOPE)\nendfunction()\n')
        command = ['cmake', '-S', str(ROOT), '-B', str(self.work), '-G', 'Ninja',
                   '-DCMAKE_C_COMPILER=' + shutil.which('clang'), '-DCMAKE_CXX_COMPILER=' + shutil.which('clang++'),
                   '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_TESTING=OFF', '-DULTIMA_PORTABLE_TOOLCHAIN=ON',
                   '-DLLVM_DIR=' + self.config.parent.as_posix()]
        result = subprocess.run(command, capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        lines = (self.work / 'ultima-distribution-Release.txt').read_text().splitlines()
        self.assertEqual(lines[3], 'static:' + archive.as_posix())
        ninja = (self.work / 'build.ninja').read_text()
        self.assertIn('CXX_EXECUTABLE_LINKER__Ultima_Release', ninja)
        self.assertIn('libLLVMCore.a', ninja)
        self.config.write_text(self.config.read_text().replace('set(${result} LLVMCore PARENT_SCOPE)',
                                                                'set(${result} MissingLLVMComponent PARENT_SCOPE)'))
        result = subprocess.run(command, capture_output=True, text=True, timeout=60)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Missing LLVM SDK component', result.stdout + result.stderr)


if __name__ == '__main__':
    unittest.main()
