"""Extract the exact CI artifact into a fresh development-extension directory."""
import hashlib
import json
from pathlib import Path
import sys
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import release


def stage(artifacts, dest):
    manifest = release.check()
    name = f"{manifest['name']}-{manifest['version']}.vsix"
    archive = artifacts / name
    checksum = artifacts / (name + '.sha256')
    if checksum.read_text(encoding='ascii').strip() != hashlib.sha256(archive.read_bytes()).hexdigest() + '  ' + name:
        raise ValueError('VSIX checksum mismatch')
    with zipfile.ZipFile(archive) as z:
        # Exact names only. Copy bytes ourselves, never extract arbitrary paths.
        expected = {release.packed_path(p) for p in release.FILES}
        files = [i.filename for i in z.infolist() if not i.is_dir()]
        if len(files) != len(set(files)) or set(files) != expected | release.METADATA:
            raise ValueError('Unexpected VSIX contents')
        packed = json.loads(z.read('extension/package.json'))
        if any(packed.get(k) != manifest.get(k) for k in ('publisher','name','version','main','engines','contributes','activationEvents')):
            raise ValueError('VSIX manifest mismatch')
        # The packaging job already verified all contents against its source.
        # Do not compare to another OS checkout (Git may change line endings).
        dest.mkdir(parents=True, exist_ok=False)
        for entry in sorted(expected):
            target = dest / entry.removeprefix('extension/')
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(z.read(entry))


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit('Usage: stage.py <artifact-directory> <new-extension-directory>')
    stage(Path(sys.argv[1]), Path(sys.argv[2]))
