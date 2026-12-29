#!/usr/bin/env python3
"""Run the Part 100 bootstrap checkpoint in a fresh directory.

Requires CMake 3.21+ and an LLVM development toolchain. No stage is skipped.
The CMake verifier, not this wrapper, performs the compiler equivalence tests.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from datetime import datetime, timezone


POSITIVE = ("good", "pointer_places", "array_decay", "local_storage",
            "negation_context", "temporary_read", "offset_query",
            "record_broadcast", "named_layout")
NEGATIVE = ("invalid", "array_decay_wrong_element", "temporary_record",
            "local_dead_invalid", "named_layout_narrow", "body", "tls", "partial")


def validate_verification(directory):
    """Check the fresh verifier's report, progress and retained IR hashes."""
    report = {}
    for line in (directory / "verified.txt").read_text(encoding="utf-8").splitlines():
        key, separator, value = line.partition("=")
        if not separator or key in report:
            raise ValueError("Malformed or duplicate verification report entry")
        report[key] = value
    for key, value in {"stages": "1,2,3", "positive-fixtures": str(len(POSITIVE)),
                       "negative-fixtures": str(len(NEGATIVE)),
                       "negative-modes": "ir,executable"}.items():
        if report.get(key) != value:
            raise ValueError(f"Unexpected verification report field: {key}")
    gates = []
    for stage in (1, 2, 3):
        if stage != 1:
            gates.append(f"build-stage{stage}")
        gates.append(f"stage{stage}-self-ir")
        for case in POSITIVE:
            gates.extend(f"stage{stage}-{case}-{step}" for step in ("ir", "link", "run"))
        for case in NEGATIVE:
            gates.extend(f"stage{stage}-{case}-reject-{mode}" for mode in ("ir", "executable"))
    expected_progress = ["Verification started"]
    for gate in gates:
        expected_progress.extend((f"START {gate}", f"PASS {gate}"))
    expected_progress.append("PASS all verification gates")
    if (directory / "progress.txt").read_text(encoding="utf-8").splitlines() != expected_progress:
        raise ValueError("Verification progress is incomplete or out of order")
    for label in ("self", *POSITIVE):
        digest = report.get(f"{label}-ir-sha256", "")
        if not re.fullmatch(r"[0-9a-fA-F]{64}", digest):
            raise ValueError(f"Invalid hash for {label}")
        if label == "good" and report.get("fixture-ir-sha256") != digest:
            raise ValueError("Inconsistent good-fixture hashes")
        for stage in (1, 2, 3):
            path = directory / f"stage{stage}-{label}.ll"
            data = path.read_bytes()
            if not data or hashlib.sha256(data).hexdigest() != digest.lower():
                raise ValueError(f"IR hash mismatch: {path}")
    return len(gates)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--output", type=Path, help="New checkpoint directory (must not exist)")
    parser.add_argument("--preset", default="release-tests", help="Configure preset (default: release-tests)")
    parser.add_argument("--llvm-dir", type=Path, help="Override LLVM_DIR (directory containing LLVMConfig.cmake)")
    parser.add_argument("--cmake", default="cmake")
    parser.add_argument("--ctest", default="ctest")
    parser.add_argument("--config", default="Release")
    args = parser.parse_args(argv)
    root = args.root.resolve()
    if not (root / "CMakeLists.txt").is_file() or not (root / "bootstrap/compile.ult").is_file():
        parser.error("Not an Ultima repository root")
    stamp = datetime.now(timezone.utc).strftime("%Y%m%d-%H%M%S-%f")
    output = (args.output or root / "build-bootstrap-checkpoints" / stamp).absolute()
    try:
        output.mkdir(parents=True, exist_ok=False)
    except OSError as exc:
        parser.error(f"Cannot create fresh checkpoint directory: {exc}")
    output = output.resolve()
    build = output / "build"
    verify = output / "verification"
    # Remove inherited driver settings so tests cannot accidentally use an
    # output mode or dependency chosen for an earlier manual invocation.
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("ULTIMA_BOOTSTRAP_")}
    status = {"status": "running", "phases": []}

    def save():
        temp = output / "checkpoint.json.tmp"
        temp.write_text(json.dumps(status, indent=2) + "\n", encoding="utf-8")
        temp.replace(output / "checkpoint.json")

    def run(name, command):
        phase = {"name": name, "command": command, "status": "running"}
        status["phases"].append(phase)
        save()
        log = output / f"{name}.log"
        print(f"{name}: {log}", flush=True)
        with log.open("wb") as stream:
            try:
                result = subprocess.run(command, cwd=root, env=env, stdout=stream,
                                        stderr=subprocess.STDOUT, check=False)
            except OSError as exc:
                phase.update(status="failed", error=str(exc))
                save()
                raise
        phase.update(status="passed" if result.returncode == 0 else "failed", exit_code=result.returncode)
        save()
        if result.returncode:
            raise RuntimeError(f"{name} exited {result.returncode}; see {log}")

    save()
    try:
        configure = [args.cmake, "--preset", args.preset, "-B", str(build),
                     "-DBUILD_TESTING=ON", f"-DULTIMA_BOOTSTRAP_VERIFY_WORK_DIR={verify}"]
        if args.llvm_dir:
            configure.append(f"-DLLVM_DIR={args.llvm_dir.resolve()}")
        run("01-configure", configure)
        build_command = [args.cmake, "--build", str(build), "--config", args.config, "--target"]
        run("02-build", build_command + ["Ultima", "ultima_bootstrap_lexer_reference"])
        run("03-regressions", [args.ctest, "--test-dir", str(build), "-C", args.config,
                               "-L", "^bootstrap$", "--output-on-failure", "--no-tests=error"])
        run("04-frontend-self-check", build_command + ["ultima_bootstrap_self_check"])
        run("05-compiler-self-check", build_command + ["ultima_bootstrap_compiler_self_check"])
        run("06-verify", build_command + ["ultima_bootstrap_verify"])
        status["verification_gates"] = validate_verification(verify)
    except (OSError, RuntimeError, ValueError, KeyboardInterrupt) as exc:
        status.update(status="failed", error=str(exc) or type(exc).__name__)
        save()
        print(f"Checkpoint not verified: {status['error']}\nArtifacts: {output}", file=sys.stderr)
        return 1
    status["status"] = "verified"
    save()
    print(f"Bootstrap checkpoint verified: {output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
