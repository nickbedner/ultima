"""Direct private socket protocol, scheduler transport and mailbox fallback."""
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import time

if not sys.platform.startswith('linux'):
    print('Direct IPC is Linux-only; skipped')
    sys.exit(0)
kind, driver, compiler = sys.argv[1:4]
driver, compiler = (str(Path(p).resolve()) for p in (driver, compiler))
assert kind in ('worker', 'ultima')


def frame(seq, source=b'main.ult', output=b'object with spaces.obj'):
    if not seq:
        source = output = b''
    return b'ULTDIR01' + struct.pack('<III', seq, len(source), len(output)) + source + output


def recv_exact(sock, count):
    data = bytearray()
    while len(data) < count:
        chunk = sock.recv(count-len(data))
        assert chunk, data
        data.extend(chunk)
    return bytes(data)


with tempfile.TemporaryDirectory(prefix='ultima direct ipc ') as folder:
    work = Path(folder)
    (work/'main.ult').write_text('int main(void) { return 0; }\n' if kind == 'worker'
                                 else 'i64 main() { return 0; }\n')
    env = dict(os.environ)
    env.pop('ULTIMA_WORKER_MAILBOX', None)

    def launch():
        parent, child = socket.socketpair()
        parent.settimeout(10)
        try:
            proc = subprocess.Popen([compiler, '--worker-ipc', str(child.fileno())],
                                    pass_fds=(child.fileno(),), cwd=work, env=env,
                                    stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        except BaseException:
            parent.close()
            raise
        finally:
            child.close()
        return parent, proc

    def finish(parent, proc):
        parent.close()
        if proc.poll() is None:
            proc.kill()
        proc.communicate(timeout=10)

    sock, proc = launch()
    try:
        for seq in range(1, 9):
            data = frame(seq, output=f'object {seq}.obj'.encode())
            # Fragment both the header and path payload, not just the ack.
            for i in range(0, len(data), 3):
                sock.sendall(data[i:i+3])
            assert recv_exact(sock, 12) == b'ULTACK01' + struct.pack('<I', seq)
            assert (work/f'object {seq}.obj').stat().st_size
        sock.sendall(frame(0))
        assert proc.wait(timeout=10) == 0
    finally:
        finish(sock, proc)

    invalid = [frame(2), b'BADMAGIC'+frame(1)[8:], frame(1, b'-c'),
               frame(1, b'bad\0name'), frame(1)[:-1],
               b'ULTDIR01'+struct.pack('<III', 1, 1024*1024+1, 1),
               b'ULTDIR01'+struct.pack('<III', 0, 1, 0)]
    for data in invalid:
        sock, proc = launch()
        try:
            sock.sendall(data)
            sock.shutdown(socket.SHUT_WR)
            assert proc.wait(timeout=10) != 0
            assert not (work/'object with spaces.obj').exists()
        finally:
            finish(sock, proc)

    # The peer disappearing while idle must terminate the worker without a
    # mailbox, parent PID polling, or a request from the supervisor.
    sock, proc = launch()
    sock.close()
    try:
        assert proc.wait(timeout=10) != 0
    finally:
        finish(sock, proc)

    def command(*units):
        return [driver, '--compiler', compiler, '--persistent-workers', '-j', '1',
                '-o', 'program.exe', *units]

    if kind == 'worker':
        (work/'slow.ult').write_text('int slow(void) { return 0; }\n')
        log = work/'events.log'
        proc = subprocess.Popen(command('slow.ult', 'main.ult'), cwd=work,
                                env=dict(env, ULTIMA_TEST_EVENT_LOG=str(log)),
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            deadline = time.monotonic()+10
            while not log.exists() or 'start slow.ult' not in log.read_text():
                assert proc.poll() is None and time.monotonic() < deadline
                time.sleep(.01)
            staging = list(work.glob('*.ultima-build-*'))
            assert len(staging) == 1
            assert not list(staging[0].glob('worker-*')), list(staging[0].iterdir())
            # The parent owns a socket, not an inotify mailbox watcher.
            fds = [os.readlink(p) for p in Path(f'/proc/{proc.pid}/fd').iterdir() if p.exists()]
            assert any(s.startswith('socket:') for s in fds), fds
            assert not any('inotify' in s for s in fds), fds
            (work/'gate.ready').touch()
            out, err = proc.communicate(timeout=20)
            assert proc.returncode == 0 and b'1 compiler processes for 2 units' in out, (out, err)
        finally:
            (work/'gate.ready').touch()
            if proc.poll() is None:
                proc.kill(); proc.communicate(timeout=10)
    if kind == 'worker':
        # A test-only compiler sends completions one byte at a time, then
        # repeats the exercise with a wrong sequence. The scheduler must
        # accumulate the first completion and reject the second.
        wrapper = work/'fragment-worker'
        wrapper.write_text('#!'+sys.executable+'\n'+r"""
import os, socket, struct, subprocess, sys, time
s = socket.socket(fileno=int(sys.argv[2]))
s.set_inheritable(False)
def exact(n):
    data = b''
    while len(data) < n:
        b = s.recv(n-len(data))
        if not b: sys.exit(2)
        data += b
    return data
while True:
    header = exact(20)
    assert header[:8] == b'ULTDIR01'
    seq, a, b = struct.unpack('<III', header[8:])
    if not seq: sys.exit(0)
    src, obj = os.fsdecode(exact(a)), os.fsdecode(exact(b))
    if subprocess.call([os.environ['IPC_TEST_COMPILER'], '-c', *sys.argv[3:], src, '-o', obj]): sys.exit(1)
    if os.environ.get('IPC_TEST_BAD_ACK'): seq += 1
    for byte in b'ULTACK01'+struct.pack('<I', seq):
        s.sendall(bytes([byte])); time.sleep(.003)
""")
        wrapper.chmod(0o700)
        cmd = [driver, '--compiler', str(wrapper), '--persistent-workers', '-j', '1', '-o', 'program.exe', 'main.ult']
        e = dict(env, IPC_TEST_COMPILER=compiler)
        good = subprocess.run(cmd, cwd=work, env=e, capture_output=True, timeout=20)
        assert good.returncode == 0, (good.stdout, good.stderr)
        original = (work/'program.exe').read_bytes()
        bad = subprocess.run(cmd, cwd=work, env=dict(e, IPC_TEST_BAD_ACK='1'), capture_output=True, timeout=20)
        assert bad.returncode and b'invalid worker completion' in bad.stderr, (bad.stdout, bad.stderr)
        assert (work/'program.exe').read_bytes() == original
    for variant in (env, dict(env, ULTIMA_WORKER_MAILBOX='1')):
        proc = subprocess.run(command('main.ult'), cwd=work, env=variant,
                              capture_output=True, timeout=20)
        assert proc.returncode == 0, (proc.stdout, proc.stderr)
        assert subprocess.run([str(work/'program.exe')], cwd=work, timeout=10).returncode == 0
        assert not list(work.glob('*.ultima-build-*'))
print('Direct IPC worker tests passed')
