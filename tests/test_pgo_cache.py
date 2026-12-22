"""Exercise the actual cache implementation without requiring LLVM headers."""
from pathlib import Path
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory(prefix='ultima pgo cache ') as folder:
    subprocess.run([str(Path(sys.argv[1]).resolve()), str(Path(sys.argv[2]).resolve())], cwd=folder, check=True)
    assert (Path(folder)/'restored.obj').read_bytes() == b'fixture object bytes'
print('PGO object cache key separation, content validation, restoration and stale publication passed')
