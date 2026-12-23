#!/usr/bin/env python3
"""Foreground Ultima compilation session; one JSON argument array per line."""
import argparse
import json
import os
import struct
import subprocess
import sys


def frame(args):
    if not isinstance(args, list) or not 0 < len(args) <= 4096:
        raise ValueError('expected a nonempty JSON argument array (at most 4096 arguments)')
    encoded = []
    for arg in args:
        if not isinstance(arg, str) or not arg or '\0' in arg:
            raise ValueError('arguments must be nonempty strings without NUL')
        raw = os.fsencode(arg) if os.name != 'nt' else arg.encode('mbcs')
        if len(raw) > 1024 * 1024:
            raise ValueError('argument too long')
        encoded.append(raw)
    if sum(map(len, encoded)) > 8 * 1024 * 1024:
        raise ValueError('request too large')
    return b'ULTDAEM1' + struct.pack('<I', len(encoded)) + b''.join(
        struct.pack('<I', len(raw)) + raw for raw in encoded)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('driver', help='path to UltimaBuild executable')
    options = parser.parse_args()
    driver = os.path.abspath(options.driver)
    proc = subprocess.Popen([driver, '--daemon-session'], stdin=subprocess.PIPE,
                            stdout=subprocess.PIPE)
    result = 0
    try:
        for line in proc.stdout:
            sys.stdout.buffer.write(line); sys.stdout.buffer.flush()
            if line.strip() == b'Ultima daemon: ready':
                break
        else:
            return proc.wait() or 1
        if sys.stdin.isatty():
            print('Enter one JSON argument array per build; EOF to quit.', file=sys.stderr)
        for line in sys.stdin:
            if not line.strip():
                continue
            try:
                request = frame(json.loads(line))
            except (ValueError, UnicodeError) as exc:
                print(f'Invalid request: {exc}', file=sys.stderr)
                result = 1
                continue
            proc.stdin.write(request); proc.stdin.flush()
            for message in proc.stdout:
                sys.stdout.buffer.write(message); sys.stdout.buffer.flush()
                if message.startswith(b'Ultima daemon: result '):
                    code = int(message.split()[-1])
                    if code:
                        result = 1
                    break
            else:
                return proc.wait() or 1
        proc.stdin.write(b'ULTDAEM1\0\0\0\0'); proc.stdin.flush()
        proc.stdin.close()
        for message in proc.stdout:
            sys.stdout.buffer.write(message)
        return proc.wait() or result
    finally:
        if not proc.stdin.closed:
            proc.stdin.close()
        if proc.poll() is None:
            # Closing input lets the daemon drain and shut down its workers.
            proc.wait()
        proc.stdout.close()


if __name__ == '__main__':
    raise SystemExit(main())
