"""Independent clients, authenticated discovery, serialization and isolation."""
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile

TOOLS = Path(__file__).resolve().parents[1] / 'tools'
sys.path.insert(0, str(TOOLS))
from ultima_build import connect, recv_exact, send

kind, driver, compiler = sys.argv[1:4]
driver, compiler = (str(Path(p).resolve()) for p in (driver, compiler))
assert kind in ('worker', 'ultima')
with tempfile.TemporaryDirectory(prefix='ultima broker ') as folder:
    root = Path(folder)
    state = root / 'state'
    env = dict(os.environ, ULTIMA_DAEMON_HOME=str(state))
    env2 = dict(env, ULTIMA_BROKER_TEST_VARIANT='different')
    work = root / 'project one'; work.mkdir()
    other = root / 'project two'; other.mkdir()
    command = [sys.executable, str(TOOLS / 'ultima_build.py'), driver]
    args = ['--compiler', compiler, '-j', '1', '-Odev', '-o', 'result with spaces.exe', 'main.ult']

    def write(directory, value):
        text = (f'int main(void) {{ return {value}; }}\n' if kind == 'worker'
                else f'i64 main() {{ return {value}; }}\n')
        (directory / 'main.ult').write_text(text)

    def invoke(argv, directory=work, environment=env):
        return subprocess.run(command + argv, cwd=directory, env=environment,
                              capture_output=True, timeout=90)

    def check(result, warm=None, ok=True):
        text = result.stdout.decode(errors='replace') + result.stderr.decode(errors='replace')
        assert (result.returncode == 0) == ok, text
        if warm is not None:
            assert f'Ultima daemon: {warm} warm workers, {1-warm} new processes' in text, text
        return text

    def execute(directory, expected):
        assert subprocess.run([str(directory / args[-2])], cwd=directory, timeout=20).returncode == expected

    def records():
        return list(state.glob('*.json'))

    def stop(directory=work, environment=env):
        return check(invoke(['--stop-daemon'], directory, environment))

    try:
        write(work, 0); write(other, 7)
        assert 'not running' in stop()
        assert not records()
        check(invoke(args), warm=0); execute(work, 0)
        [record] = records()
        first = json.loads(record.read_text())
        write(work, 3)
        text = check(invoke(args), warm=1)
        assert 'Ultima worker: request 2:' in text, text
        execute(work, 3)
        assert json.loads(record.read_text()) == first

        # A local peer without the secret cannot issue a build.
        with socket.create_connection(('127.0.0.1', first['port']), timeout=5) as sock:
            assert len(recv_exact(sock, 32)) == 32
            sock.sendall(b'\0' * 64)
            assert sock.recv(1) == b''
        # An authenticated but malformed frame must not poison the native pool.
        with connect(record) as sock:
            send(sock, b'B', b'ULTDAEM1' + struct.pack('<II', 1, 4) + b'x')
            assert sock.recv(1) == b''
        check(invoke(args), warm=1)

        # Simultaneous invocations serialize through the same kernel lock.
        procs = [subprocess.Popen(command + args, cwd=work, env=env,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE) for _ in range(2)]
        try:
            for proc in procs:
                out, err = proc.communicate(timeout=90)
                check(subprocess.CompletedProcess(proc.args, proc.returncode, out, err), warm=1)
        finally:
            for proc in procs:
                if proc.poll() is None:
                    proc.kill(); proc.wait()
        assert json.loads(record.read_text()) == first
        execute(work, 3)
        previous = (work / args[-2]).read_bytes()
        (work / 'main.ult').write_text('invalid source !\n')
        check(invoke(args), ok=False)
        assert (work / args[-2]).read_bytes() == previous
        write(work, 0); check(invoke(args), warm=0)
        execute(work, 0)

        # Two simultaneous cold clients must launch just one native session.
        procs = [subprocess.Popen(command + args, cwd=other, env=env,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE) for _ in range(2)]
        try:
            texts = []
            for proc in procs:
                out, err = proc.communicate(timeout=90)
                texts.append(check(subprocess.CompletedProcess(proc.args, proc.returncode, out, err)))
            assert sum('0 warm workers, 1 new processes' in text for text in texts) == 1, texts
            assert sum('1 warm workers, 0 new processes' in text for text in texts) == 1, texts
        finally:
            for proc in procs:
                if proc.poll() is None:
                    proc.kill(); proc.wait()
        execute(other, 7)
        check(invoke(args, other), warm=1)
        check(invoke(args, work, env2), warm=0)
        assert len(records()) == 3
        assert 'stopped' in stop(other)
        assert 'stopped' in stop(work, env2)
        assert records() == [record]
        check(invoke(args), warm=1)
        assert 'stopped' in stop()
        assert not records()
        assert not list(work.glob('.ultima-daemon.ultima-build-*'))
        assert not list(other.glob('.ultima-daemon.ultima-build-*'))

        # A stale discovery file without a kernel owner is never trusted.
        record.write_text(json.dumps(first))
        check(invoke(args), warm=0)
        assert json.loads(record.read_text())['key'] != first['key']
        assert 'stopped' in stop()
        assert not records()
    finally:
        for directory, environment in ((work, env), (other, env), (work, env2)):
            stop(directory, environment)
print('Daemon broker', kind, 'passed')
