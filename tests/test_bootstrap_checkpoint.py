"""Test checkpoint orchestration without an LLVM installation."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("checkpoint", ROOT / "tools/bootstrap_checkpoint.py")
checkpoint = importlib.util.module_from_spec(spec)
spec.loader.exec_module(checkpoint)


def synthetic_verification(directory):
    directory.mkdir()
    report = ["stages=1,2,3", "positive-fixtures=9", "negative-fixtures=8", "negative-modes=ir,executable"]
    progress = ["Verification started"]

    def gate(label):
        progress.extend(("START " + label, "PASS " + label))

    for stage in (1, 2, 3):
        if stage != 1:
            gate(f"build-stage{stage}")
        gate(f"stage{stage}-self-ir")
        for name in checkpoint.POSITIVE:
            for suffix in ("ir", "link", "run"):
                gate(f"stage{stage}-{name}-{suffix}")
        for name in checkpoint.NEGATIVE:
            for mode in ("ir", "executable"):
                gate(f"stage{stage}-{name}-reject-{mode}")
        for name in ("self", *checkpoint.POSITIVE):
            data = f"synthetic test only: {name}\n".encode()
            (directory / f"stage{stage}-{name}.ll").write_bytes(data)
            if stage == 1:
                digest = hashlib.sha256(data).hexdigest()
                report.append(f"{name}-ir-sha256={digest}")
                if name == "good":
                    report.append(f"fixture-ir-sha256={digest}")
    progress.append("PASS all verification gates")
    (directory / "progress.txt").write_text("\n".join(progress) + "\n", encoding="utf-8")
    (directory / "verified.txt").write_text("\n".join(report) + "\n", encoding="utf-8")


class CheckpointTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.output = Path(self.temp.name) / "new checkpoint"

    def invoke(self, fail_at=None, artifacts=True):
        calls = []

        def fake_run(command, **kwargs):
            calls.append(command)
            self.assertFalse(any(k.upper().startswith("ULTIMA_BOOTSTRAP_") for k in kwargs["env"]))
            if command[-1] == "ultima_bootstrap_verify" and artifacts:
                synthetic_verification(self.output / "verification")
            return subprocess.CompletedProcess(command, 7 if len(calls) == fail_at else 0)

        with patch.object(checkpoint.subprocess, "run", side_effect=fake_run), patch.dict(os.environ, {"ULTIMA_BOOTSTRAP_SOURCE": "stale"}):
            code = checkpoint.main(["--root", str(ROOT), "--output", str(self.output)])
        return code, calls, json.loads((self.output / "checkpoint.json").read_text())

    def test_success(self):
        code, calls, result = self.invoke()
        self.assertEqual(code, 0)
        self.assertEqual(len(calls), 6)
        self.assertEqual(result["status"], "verified")
        self.assertEqual(result["verification_gates"], 134)
        self.assertEqual(calls[-1][-1], "ultima_bootstrap_verify")

    def test_failure_stops_pipeline(self):
        code, calls, result = self.invoke(fail_at=3)
        self.assertEqual(code, 1)
        self.assertEqual(len(calls), 3)
        self.assertEqual(result["status"], "failed")
        self.assertEqual(result["phases"][-1]["exit_code"], 7)
        self.assertFalse((self.output / "verification").exists())

    def test_success_exit_without_artifacts_is_failure(self):
        code, calls, result = self.invoke(artifacts=False)
        self.assertEqual(code, 1)
        self.assertEqual(len(calls), 6)
        self.assertEqual(result["status"], "failed")

    def test_corrupt_ir_rejected(self):
        synthetic_verification(self.output)
        (self.output / "stage2-self.ll").write_text("divergent", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "IR hash mismatch"):
            checkpoint.validate_verification(self.output)

    def test_incomplete_progress_rejected(self):
        synthetic_verification(self.output)
        path = self.output / "progress.txt"
        path.write_text(path.read_text().replace("PASS stage1-good-run\n", ""))
        with self.assertRaisesRegex(ValueError, "progress"):
            checkpoint.validate_verification(self.output)

    def test_existing_directory_refused(self):
        self.output.mkdir()
        marker = self.output / "keep.txt"
        marker.write_text("keep")
        with self.assertRaises(SystemExit):
            checkpoint.main(["--root", str(ROOT), "--output", str(self.output)])
        self.assertEqual(marker.read_text(), "keep")


if __name__ == "__main__":
    unittest.main()
