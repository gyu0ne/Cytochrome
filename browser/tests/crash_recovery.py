#!/usr/bin/env python3
"""Actual process exits without C++ destructors; isolated synthetic product DBs."""

import subprocess
import sys
import tempfile
from pathlib import Path


def main():
    executable = str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(
        prefix="foundation-crash-", dir=Path.cwd()
    ) as directory:
        root = Path(directory)

        def run(mode, name, expected=0):
            result = subprocess.run(
                [executable, mode, name],
                cwd=root,
                capture_output=True,
                timeout=15,
                check=False,
            )
            if result.returncode != expected:
                raise RuntimeError(
                    f"{mode}: exit {result.returncode}, expected {expected}; "
                    + result.stderr.decode("utf-8", errors="replace")
                )

        run("--seed", "rollback.sqlite")
        run("--crash-uncommitted", "rollback.sqlite", 73)
        if not (root / "rollback.sqlite-wal").exists():
            raise RuntimeError("Expected uncommitted WAL before rollback recovery")
        run("--verify-old", "rollback.sqlite")
        print("PASS abrupt uncommitted topology rollback")
        run("--seed", "commit.sqlite")
        run("--crash-committed", "commit.sqlite", 74)
        if not (root / "commit.sqlite-wal").exists():
            raise RuntimeError("Expected surviving WAL before recovery")
        run("--verify-new", "commit.sqlite")
        print("PASS committed topology WAL recovery; same Tab IDs, one owner")
        run("--seed", "migration.sqlite")
        run("--prepare-v1", "migration.sqlite")
        run("--crash-migration", "migration.sqlite", 75)
        run("--verify-old", "migration.sqlite")
        print("PASS interrupted migration rollback and retry")


if __name__ == "__main__":
    main()
