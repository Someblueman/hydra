"""Fingerprint a Hydra checkout independently from the benchmark harness."""

from __future__ import annotations

import subprocess
from pathlib import Path
from typing import Any

from bench_i1_fixture import sha


def runtime_provenance(source: Path) -> dict[str, Any]:
    result = subprocess.run(
        ["git", "rev-parse", "HEAD"],
        cwd=source,
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode:
        raise ValueError("the measured runtime must be a git checkout")
    names = (
        subprocess.check_output(["git", "ls-files", "-z"], cwd=source)
        .decode()
        .split("\0")
    )
    return {
        "kind": "checkout",
        "git_head": result.stdout.strip(),
        "files": {
            name: sha(source / name)
            for name in names
            if name and (source / name).is_file()
        },
        "binding": "Working bytes fingerprinted separately from HEAD; dirty source is not implied committed.",
    }


def identities(source: Path, build: Path, observer: Path) -> dict[str, str]:
    harness = Path(__file__).resolve().parent.parent
    runtime = runtime_provenance(source)
    files = {"runtime/" + name: digest for name, digest in runtime["files"].items()}
    paths = [
        *sorted((harness / "scripts").glob("bench_i1*.py")),
        harness / "scripts/bench-i1.py",
        harness / "tests/fixtures/agents/item10-worker.py",
        harness / "tests/c/test_tui_pty.c",
        *sorted((harness / "tests/c").glob("test_tui_*.inc")),
        harness / "tests/test_bench_i1.sh",
    ]
    files.update(
        {"harness/" + str(path.relative_to(harness)): sha(path) for path in paths}
    )
    files.update(
        {
            "binary/" + name: sha(build / name)
            for name in ("hydra-core", "hydra-tui", "hydra-fleet")
        }
    )
    files["binary/observer"] = sha(observer)
    return files
