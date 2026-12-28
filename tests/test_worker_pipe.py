"""Native Windows worker endpoint and overlapped scheduler integration."""
import ctypes as C
from ctypes import wintypes as W
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time
import uuid

if sys.platform != 'win32':
    print('Windows-only worker pipe tests; skipped')
    sys.exit(0)

driver, compiler, fixture = (str(Path(p).resolve()) for p in sys.argv[1:4])
k = C.WinDLL('kernel32', use_last_error=True)
INVALID = C.c_void_p(-1).value


def api(name, restype, *types):
    f = getattr(k, name)
    f.restype, f.argtypes = restype, types
    return f


class Security(C.Structure):
    _fields_ = [('length', W.DWORD), ('descriptor', C.c_void_p), ('inherit', W.BOOL)]


named = api('CreateNamedPipeW', W.HANDLE, W.LPCWSTR, W.DWORD, W.DWORD, W.DWORD,
            W.DWORD, W.DWORD, W.DWORD, C.c_void_p)
open_file = api('CreateFileW', W.HANDLE, W.LPCWSTR, W.DWORD, W.DWORD, C.c_void_p,
                W.DWORD, W.DWORD, W.HANDLE)
connect = api('ConnectNamedPipe', W.BOOL, W.HANDLE, C.c_void_p)
close = api('CloseHandle', W.BOOL, W.HANDLE)
write = api('WriteFile', W.BOOL, W.HANDLE, C.c_void_p, W.DWORD, C.POINTER(W.DWORD), C.c_void_p)
read = api('ReadFile', W.BOOL, W.HANDLE, C.c_void_p, W.DWORD, C.POINTER(W.DWORD), C.c_void_p)
peek = api('PeekNamedPipe', W.BOOL, W.HANDLE, C.c_void_p, W.DWORD, C.c_void_p,
           C.POINTER(W.DWORD), C.c_void_p)


def frame(seq, source=b'main with spaces.ult', output=b'output with spaces.obj'):
    if not seq:
        source = output = b''
    return b'ULTDIR01' + struct.pack('<III', seq, len(source), len(output)) + source + output


def send(pipe, data):
    count = W.DWORD()
    assert write(pipe, C.create_string_buffer(data), len(data), C.byref(count), None), C.get_last_error()
    assert count.value == len(data)


def exact(pipe, proc, length):
    data = bytearray()
    deadline = time.monotonic() + 30
    while len(data) < length:
        available = W.DWORD()
        assert peek(pipe, None, 0, None, C.byref(available), None), C.get_last_error()
        if not available.value:
            assert proc.poll() is None and time.monotonic() < deadline, proc.poll()
            time.sleep(.005)
            continue
        size = min(available.value, length-len(data))
        buffer, count = C.create_string_buffer(size), W.DWORD()
        assert read(pipe, buffer, size, C.byref(count), None) and count.value
        data.extend(buffer.raw[:count.value])
    return bytes(data)


with tempfile.TemporaryDirectory(prefix='ultima pipe ') as folder:
    work = Path(folder)
    source = 'main with spaces.ult'
    (work/source).write_text('i64 main() { return 0; }\n')
    env = dict(os.environ)
    env.pop('ULTIMA_WORKER_MAILBOX', None)
    sharing = subprocess.run([fixture, '--mailbox-sharing'], cwd=work,
                             capture_output=True, timeout=15)
    assert sharing.returncode == 0, (sharing.stdout, sharing.stderr)

    def launch():
        name = r'\\.\pipe\UltimaTest-' + uuid.uuid4().hex
        server = named(name, 3 | 0x80000, 8, 1, 65536, 65536, 0, None)
        assert server not in (None, INVALID), C.get_last_error()
        client = INVALID
        try:
            sa = Security(C.sizeof(Security), None, True)
            client = open_file(name, 0xC0000000, 0, C.byref(sa), 3, 0, None)
            assert client not in (None, INVALID), C.get_last_error()
            assert connect(server, None) or C.get_last_error() == 535
            info = subprocess.STARTUPINFO(lpAttributeList={'handle_list': [client]})
            proc = subprocess.Popen([compiler, '--worker-ipc', str(client)], cwd=work,
                                    env=env, startupinfo=info, close_fds=True,
                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            return server, proc
        except BaseException:
            close(server)
            raise
        finally:
            if client not in (None, INVALID):
                close(client)

    def finish(pipe, proc):
        if pipe is not None:
            close(pipe)
        if proc.poll() is None:
            proc.kill()
        proc.wait(timeout=15)

    pipe, proc = launch()
    try:
        for seq in range(1, 9):
            output = f'output {seq}.obj' if seq > 1 else 'seed.obj'
            data = frame(seq, output=output.encode())
            for i in range(0, len(data), 3):
                send(pipe, data[i:i+3])
            assert exact(pipe, proc, 12) == b'ULTACK01' + struct.pack('<I', seq)
            assert (work/output).stat().st_size
        send(pipe, frame(0))
        assert proc.wait(timeout=15) == 0
    finally:
        finish(pipe, proc)

    for data in (frame(2), b'BADMAGIC'+frame(1)[8:], frame(1, b'-c'),
                 frame(1, b'bad\0name'), b'ULTDIR01'+struct.pack('<III', 1, 1048577, 1),
                 b'ULTDIR01'+struct.pack('<III', 0, 1, 0)):
        pipe, proc = launch()
        try:
            send(pipe, data)
            assert proc.wait(timeout=15) != 0
            assert not (work/'output with spaces.obj').exists()
        finally:
            finish(pipe, proc)

    for data in (b'', frame(1)[:-1]):
        pipe, proc = launch()
        try:
            if data:
                send(pipe, data)
            close(pipe); pipe = None
            assert proc.wait(timeout=15) != 0
        finally:
            finish(pipe, proc)

    def command(worker, units=(source,), jobs=1):
        return [driver, '--compiler', worker, '--persistent-workers', '-j', str(jobs),
                '-o', 'program.exe', *units]

    for mode in ('good', 'wrong', 'partial', 'silent'):
        for name in ('worker.ready', 'gate.ready'):
            (work/name).unlink(missing_ok=True)
        p = subprocess.Popen(command(fixture), cwd=work, env=dict(env, ULTIMA_PIPE_FIXTURE_MODE=mode),
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            deadline = time.monotonic()+15
            while not (work/'worker.ready').exists():
                assert p.poll() is None and time.monotonic() < deadline
                time.sleep(.01)
            staging = list(work.glob('*.ultima-build-*'))
            assert len(staging) == 1 and not list(staging[0].glob('worker-*')), staging
            (work/'gate.ready').touch()
            out, err = p.communicate(timeout=30)
            if mode == 'good':
                assert p.returncode == 0, (out, err)
                assert b'1 compiler processes for 1 units' in out
                original = (work/'program.exe').read_bytes()
            else:
                assert p.returncode and b'Compilation failed:' in err, (out, err)
                assert (work/'program.exe').read_bytes() == original
                assert b'UltimaBuild: linking' not in out
            assert not list(work.glob('*.ultima-build-*'))
        finally:
            (work/'gate.ready').touch()
            if p.poll() is None:
                p.kill(); p.communicate(timeout=15)

    for variant in (env, dict(env, ULTIMA_WORKER_MAILBOX='1')):
        p = subprocess.run(command(compiler), cwd=work, env=variant, capture_output=True, timeout=60)
        assert p.returncode == 0, (variant.get('ULTIMA_WORKER_MAILBOX', 'direct IPC'), p.stdout, p.stderr)
        assert subprocess.run([str(work/'program.exe')], cwd=work, timeout=15).returncode == 0

    # The real frontend exercises distinct worker handles in a parallel link.
    units = [source]
    for i in range(7):
        name = f'part {i}.ult'
        (work/name).write_text(f'u32 part_{i}() {{ return {i}; }}\n')
        units.append(name)
    p = subprocess.run(command(compiler, units, 8), cwd=work, env=env, capture_output=True, timeout=90)
    assert p.returncode == 0 and p.stdout.count(b'Ultima worker: request ') == len(units), (p.stdout, p.stderr)
    assert subprocess.run([str(work/'program.exe')], cwd=work, timeout=15).returncode == 0
print('Windows direct IPC worker tests passed')
