"""Extract the exact CI artifact into a fresh development-extension directory."""
import hashlib
from pathlib import Path
import sys
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import release


def stage(artifacts, dest, root=release.ROOT):
    manifest = release.check(root)
    name = f"{manifest['name']}-{manifest['version']}.vsix"
    archive = artifacts / name
    checksum = artifacts / (name + '.sha256')
    if checksum.read_text(encoding='ascii').strip() != hashlib.sha256(archive.read_bytes()).hexdigest() + '  ' + name:
        raise ValueError('VSIX checksum mismatch')
    # Revalidate against this checkout, normalizing only text line endings
    # because the package job and editor jobs may use different Git settings.
    release.verify(archive, root, manifest, normalize_line_endings=True)
    with zipfile.ZipFile(archive) as z:
        expected = {release.packed_path(p) for p in release.FILES}
        # Exact names only. Copy bytes ourselves, never extract arbitrary paths.
        dest.mkdir(parents=True, exist_ok=False)
        for entry in sorted(expected):
            target = dest / entry.removeprefix('extension/')
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(z.read(entry))


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit('Usage: stage.py <artifact-directory> <new-extension-directory>')
    stage(Path(sys.argv[1]), Path(sys.argv[2]))
