#!/usr/bin/env python3
"""Committed browsing WAL survives an actual process without destructors."""

import sqlite3
import subprocess
import sys
import tempfile
from contextlib import closing
from pathlib import Path

with tempfile.TemporaryDirectory(
    prefix="browsing-recovery-", dir=Path.cwd()
) as directory:
    path = Path(directory) / "state.db"
    # The normal test exercises schema migration; copy its product identity schema
    # by invoking a dedicated seed mode on the same executable.
    exe = str(Path(sys.argv[1]).resolve())
    subprocess.run([exe, "--seed", str(path)], check=True, timeout=15)
    result = subprocess.run([exe, "--crash", str(path)], check=False, timeout=15)
    assert result.returncode == 76
    assert Path(str(path) + "-wal").exists()
    subprocess.run([exe, "--verify", str(path)], check=True, timeout=15)
    with closing(sqlite3.connect(path)) as db:
        assert db.execute("PRAGMA integrity_check").fetchone()[0] == "ok"
    print("PASS actual abrupt browsing-data WAL recovery")
