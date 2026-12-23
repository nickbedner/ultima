#!/usr/bin/env python3
"""Automatic local Ultima build client: ultima_build.py DRIVER [BUILD ARGS]."""
from contextlib import contextmanager
import hashlib
import hmac
import json
import os
from pathlib import Path
import secrets
import socket
import stat
import struct
import subprocess
import sys
import time

from ultima_daemon import frame

START_TIMEOUT = 30
IO_TIMEOUT = 30
MAX_MESSAGE = 16 * 1024 * 1024
LOG_CHUNK = 64 * 1024
STATE_VERSION = 1
DEFAULT_IDLE_SECONDS = 300
MAX_SESSIONS = 8


def idle_seconds():
    value = int(os.environ.get("ULTIMA_DAEMON_IDLE_SECONDS", DEFAULT_IDLE_SECONDS))
    if not 1 <= value <= 86400:
        raise ValueError("ULTIMA_DAEMON_IDLE_SECONDS must be between 1 and 86400")
    return value


def file_hash(path):
    digest = hashlib.sha256()
    with open(path, 'rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(block)
    return digest.hexdigest()


def identity(driver):
    # All environment entries are significant; never persist the environment itself.
    data = [STATE_VERSION, str(Path.cwd().resolve()), str(driver), file_hash(driver),
            str(Path(sys.executable).resolve()), file_hash(Path(__file__)),
            file_hash(Path(__file__).with_name('ultima_daemon.py')),
            sorted(os.environ.items())]
    return hashlib.sha256(json.dumps(data, ensure_ascii=True).encode('ascii')).hexdigest()


def state_dir():
    default = (Path(os.environ.get('LOCALAPPDATA', str(Path.home()))) / 'Ultima' / 'daemon'
               if os.name == 'nt' else Path.home() / '.ultima-daemon')
    root = Path(os.environ.get('ULTIMA_DAEMON_HOME', str(default))).absolute()
    root.mkdir(mode=0o700, parents=True, exist_ok=True)
    info = root.lstat()
    if not stat.S_ISDIR(info.st_mode) or root.is_symlink():
        raise RuntimeError('daemon state must be a real private directory')
    if os.name != 'nt' and (info.st_uid != os.getuid() or info.st_mode & 0o077):
        raise RuntimeError('daemon state directory must be owned by you and mode 0700')
    # On Windows the default LOCALAPPDATA inherits the account's private ACL.
    # A custom directory must likewise be private to this user.
    return root


class Lock:
    """Kernel-released lock, never unlink lock files (which could split ownership)."""
    def __init__(self, path):
        self.stream = open(path, 'a+b')
        self.locked = False

    def acquire(self, wait=True):
        while True:
            try:
                if os.name == 'nt':
                    import msvcrt
                    self.stream.seek(0)
                    msvcrt.locking(self.stream.fileno(), msvcrt.LK_NBLCK, 1)
                else:
                    import fcntl
                    fcntl.flock(self.stream.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
                self.locked = True
                return True
            except OSError as exc:
                import errno
                if exc.errno not in (errno.EACCES, errno.EAGAIN, errno.EDEADLK):
                    raise
                if not wait:
                    return False
                time.sleep(0.05)

    def close(self):
        # Closing the only handle releases its lock on either OS.
        self.stream.close()
        self.locked = False


@contextmanager
def locked(path):
    lock = Lock(path)
    try:
        lock.acquire()
        yield
    finally:
        lock.close()


def held(path):
    lock = Lock(path)
    try:
        return not lock.acquire(False)
    finally:
        lock.close()


def reserve_slot(root):
    # A fixed number of kernel locks bounds simultaneous brokers for this
    # state directory, including concurrent launches of different identities.
    for index in range(MAX_SESSIONS):
        lock = Lock(root / f'slot-{index}.lock')
        try:
            if lock.acquire(False):
                return lock
        except BaseException:
            lock.close()
            raise
        lock.close()
    return None


def valid_key(key_name):
    return len(key_name) == 64 and all(c in '0123456789abcdef' for c in key_name)


def list_sessions(root):
    # No authentication keys or environment contents are printed. Records are
    # a snapshot only; lock state may change immediately after observation.
    for path in sorted(root.glob('*.json')):
        key_name = path.stem
        if not valid_key(key_name):
            continue
        try:
            with path.open(encoding='ascii') as stream:
                record = json.load(stream)
        except (OSError, ValueError, UnicodeError):
            record = {}
        if not isinstance(record, dict):
            record = {}
        status = ('running' if held(root / (key_name + '.owner')) else
                  'draining' if held(root / (key_name + '.native')) else 'stale')
        print(f'{key_name} {status} {record.get("cwd", "")}')
    return 0


def stop_session(root, key_name):
    if not valid_key(key_name):
        raise ValueError('invalid daemon session identifier')
    path = root / (key_name + '.json')
    with locked(root / (key_name + '.request')):
        if not held(root / (key_name + '.owner')):
            if held(root / (key_name + '.native')):
                raise RuntimeError('native daemon still draining; retry after it exits')
            path.unlink(missing_ok=True)
            print('Ultima daemon: not running')
            return 0
        with connect(path) as sock:
            send(sock, b'S')
            sock.settimeout(None)
            kind, data = receive(sock)
            if kind != b'R' or len(data) != 4:
                raise ValueError('invalid daemon shutdown response')
            code = struct.unpack('!I', data)[0]
        with locked(root / (key_name + '.owner')):
            pass
        print('Ultima daemon: stopped')
        return code


def recv_exact(sock, count):
    data = bytearray()
    while len(data) < count:
        block = sock.recv(count - len(data))
        if not block:
            raise EOFError('daemon connection closed')
        data.extend(block)
    return bytes(data)


def proof(key, role, first, second):
    return hmac.digest(key, b'ULTIMA-BROKER-1:' + role + first + second, 'sha256')


def authenticate_server(sock, key):
    first = recv_exact(sock, 32)
    second = secrets.token_bytes(32)
    sock.sendall(second + proof(key, b'client', first, second))
    if not hmac.compare_digest(recv_exact(sock, 32), proof(key, b'server', first, second)):
        raise ValueError('daemon authentication failed')


def authenticate_client(sock, key):
    first = secrets.token_bytes(32)
    sock.sendall(first)
    message = recv_exact(sock, 64)
    second, signature = message[:32], message[32:]
    if not hmac.compare_digest(signature, proof(key, b'client', first, second)):
        raise ValueError('client authentication failed')
    sock.sendall(proof(key, b'server', first, second))


def send(sock, kind, data=b''):
    if len(data) > MAX_MESSAGE:
        raise ValueError('message too large')
    sock.sendall(kind + struct.pack('!I', len(data)) + data)


def receive(sock):
    header = recv_exact(sock, 5)
    length = struct.unpack('!I', header[1:])[0]
    if length > MAX_MESSAGE:
        raise ValueError('message too large')
    return header[:1], recv_exact(sock, length)


def publish(path, state):
    temp = path.with_name(path.name + '.' + secrets.token_hex(12) + '.tmp')
    try:
        fd = os.open(temp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, 'w', encoding='ascii') as out:
            json.dump(state, out)
        os.replace(temp, path)
    finally:
        temp.unlink(missing_ok=True)


def connect(path):
    with path.open(encoding='ascii') as stream:
        state = json.load(stream)
    if (state['version'] != STATE_VERSION or type(state['port']) is not int
            or not 0 < state['port'] <= 65535):
        raise ValueError('invalid daemon discovery record')
    key = bytes.fromhex(state['key'])
    if len(key) != 32:
        raise ValueError('invalid daemon authentication key')
    sock = socket.create_connection(('127.0.0.1', state['port']), timeout=IO_TIMEOUT)
    try:
        authenticate_server(sock, key)
        return sock
    except BaseException:
        sock.close()
        raise


def validate_frame(payload):
    if len(payload) < 12 or payload[:8] != b'ULTDAEM1':
        raise ValueError('invalid native request header')
    count = struct.unpack_from('<I', payload, 8)[0]
    if not 0 < count <= 4096:
        raise ValueError('invalid argument count')
    offset, total = 12, 0
    for _ in range(count):
        if len(payload) - offset < 4:
            raise ValueError('truncated argument length')
        size = struct.unpack_from('<I', payload, offset)[0]
        offset += 4
        total += size
        if (not 0 < size <= 1024 * 1024 or total > 8 * 1024 * 1024
                or len(payload) - offset < size or b'\0' in payload[offset:offset + size]):
            raise ValueError('invalid native argument')
        offset += size
    if offset != len(payload):
        raise ValueError('trailing native request bytes')


def serve(driver, root, key_name):
    path = root / (key_name + '.json')
    owner = Lock(root / (key_name + '.owner'))
    proc = None
    slot = None
    retirement = None
    published = False
    try:
        if not owner.acquire(False):
            return 1
        slot = reserve_slot(root)
        if slot is None:
            return 3
        idle = idle_seconds()
        key = secrets.token_bytes(32)
        marker = secrets.token_hex(32)
        result_prefix = ('Ultima daemon: result ' + marker + ' ').encode('ascii')
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as listener:
            listener.bind(('127.0.0.1', 0))
            listener.listen(8)
            listener.settimeout(min(1, idle))
            proc = subprocess.Popen([str(driver), '--daemon-session', marker,
                                     str(root / (key_name + '.native'))],
                                    stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT)
            if proc.stdout.readline(LOG_CHUNK).strip() != ('Ultima daemon: ready ' + marker).encode('ascii'):
                raise RuntimeError('native daemon did not become ready')
            publish(path, {'version': STATE_VERSION, 'port': listener.getsockname()[1],
                           'key': key.hex(), 'pid': os.getpid(), 'native_pid': proc.pid,
                           'cwd': str(Path.cwd()), 'driver': str(driver)})
            published = True
            last_activity = time.monotonic()
            while proc.poll() is None:
                if time.monotonic() - last_activity >= idle:
                    # The official client holds this lock before discovery and
                    # through its result. Retire only if no client is in flight,
                    # holding the lock through owner release and record removal.
                    retirement = Lock(root / (key_name + '.request'))
                    if retirement.acquire(False):
                        break
                    retirement.close()
                    retirement = None
                try:
                    client, _ = listener.accept()
                except socket.timeout:
                    continue
                with client:
                    client.settimeout(IO_TIMEOUT)
                    try:
                        authenticate_client(client, key)
                        kind, payload = receive(client)
                        if kind == b'S' and not payload:
                            # Close the native input, drain diagnostics, and wait
                            # before acknowledging shutdown to the client.
                            proc.stdin.close()
                            while proc.stdout.read(LOG_CHUNK):
                                pass
                            code = proc.wait()
                            send(client, b'R', struct.pack('!I', int(code != 0)))
                            break
                        if kind != b'B':
                            raise ValueError('unknown request')
                        validate_frame(payload)
                        request = payload
                    except (OSError, EOFError, ValueError, UnicodeError):
                        continue
                    # No automatic replay once a request is forwarded. A client
                    # disappearing must not interrupt or duplicate publication.
                    proc.stdin.write(request)
                    proc.stdin.flush()
                    connected = True
                    while True:
                        line = proc.stdout.readline(LOG_CHUNK)
                        if not line:
                            raise RuntimeError('native daemon exited during build')
                        if line.startswith(result_prefix):
                            code = int(line[len(result_prefix):].strip())
                            if connected:
                                try:
                                    send(client, b'R', struct.pack('!I', code))
                                except OSError:
                                    pass
                            last_activity = time.monotonic()
                            break
                        if connected:
                            try:
                                send(client, b'L', line)
                            except OSError:
                                connected = False
            return 0
    finally:
        try:
            if proc is not None:
                if not proc.stdin.closed:
                    proc.stdin.close()
                # Drain any final output rather than deadlocking on a full pipe.
                while proc.stdout.read(LOG_CHUNK):
                    pass
                proc.stdout.close()
                proc.wait()
        finally:
            if published:
                path.unlink(missing_ok=True)
            owner.close()
            if slot is not None:
                slot.close()
            if retirement is not None:
                retirement.close()


def launch(driver, root, key_name):
    options = ({'creationflags': subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP}
               if os.name == 'nt' else {'start_new_session': True})
    proc = subprocess.Popen([sys.executable, str(Path(__file__).resolve()), '--serve',
                             str(driver), str(root), key_name], stdin=subprocess.DEVNULL,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **options)
    path = root / (key_name + '.json')
    deadline = time.monotonic() + START_TIMEOUT
    try:
        while time.monotonic() < deadline:
            if path.exists():
                return connect(path)
            if proc.poll() is not None:
                if proc.returncode == 3:
                    raise RuntimeError(f'daemon session limit ({MAX_SESSIONS}) reached; use --list-daemons and --stop-session')
                raise RuntimeError(f'daemon startup failed (exit {proc.returncode})')
            time.sleep(0.05)
        raise RuntimeError('daemon startup timed out')
    except BaseException:
        # A failed startup must not leave a second broker starting later.
        if proc.poll() is None:
            proc.terminate()
            proc.wait()
        raise


def client(driver, args, stop=False):
    root = state_dir()
    key_name = identity(driver)
    path = root / (key_name + '.json')
    idle_seconds()  # reject invalid configuration before starting a broker
    if stop:
        return stop_session(root, key_name)
    # Serialize clients for the entire request, not merely discovery. The native
    # driver has one fixed cwd and an exclusive sequential worker pool.
    with locked(root / (key_name + '.request')):
        owner = Lock(root / (key_name + '.owner'))
        try:
            stale = owner.acquire(False)
            if stale:
                if held(root / (key_name + '.native')):
                    raise RuntimeError('previous native daemon still draining; retry after it exits')
                path.unlink(missing_ok=True)
        finally:
            owner.close()
        if stale:
            sock = launch(driver, root, key_name)
        else:
            # An interrupted client may have left a build running. Never spawn
            # a second broker while the kernel still reports a live owner.
            try:
                sock = connect(path)
            except (OSError, EOFError, ValueError, KeyError, TypeError):
                owner = Lock(root / (key_name + '.owner'))
                try:
                    if not owner.acquire(False):
                        raise
                    if held(root / (key_name + '.native')):
                        raise RuntimeError('previous native daemon still draining; retry after it exits')
                    path.unlink(missing_ok=True)
                finally:
                    owner.close()
                sock = launch(driver, root, key_name)
        with sock:
            send(sock, b'B', frame(args))
            sock.settimeout(None)  # builds are not subject to an arbitrary timeout
            while True:
                kind, data = receive(sock)
                if kind == b'L':
                    sys.stdout.buffer.write(data)
                    sys.stdout.buffer.flush()
                elif kind == b'R' and len(data) == 4:
                    code = struct.unpack('!I', data)[0]
                    break
                else:
                    raise ValueError('invalid daemon response')
        return code


def main():
    args = sys.argv[1:]
    if not args or args[0] in ('-h', '--help'):
        print('Usage: ultima_build.py DRIVER [normal UltimaBuild arguments]\n'
              '       ultima_build.py DRIVER --stop-daemon\n'
              '       ultima_build.py --list-daemons\n'
              '       ultima_build.py --stop-session SESSION_ID')
        return 0 if args else 2
    try:
        if args[0] == '--serve' and len(args) == 4:
            return serve(Path(args[1]), Path(args[2]), args[3])
        if args == ['--list-daemons']:
            return list_sessions(state_dir())
        if len(args) == 2 and args[0] == '--stop-session':
            return stop_session(state_dir(), args[1])
        driver = Path(args.pop(0)).resolve(strict=True)
        stop = args == ['--stop-daemon']
        if not stop:
            frame(args)  # validate before starting or contacting a daemon
        return client(driver, args, stop)
    except (OSError, EOFError, RuntimeError, ValueError, KeyError, TypeError) as exc:
        print(f'Ultima daemon: {exc}', file=sys.stderr)
        print('No build is automatically retried.', file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print('Ultima daemon: client interrupted; submitted build may finish.', file=sys.stderr)
        return 130


if __name__ == '__main__':
    raise SystemExit(main())
