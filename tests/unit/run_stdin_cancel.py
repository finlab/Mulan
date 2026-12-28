#!/usr/bin/env python3
"""Issue #615: a cancelled blocking stdin read must not consume/lose later input."""

from __future__ import annotations

import pathlib
import subprocess
import sys
import time


def main() -> int:
    if len(sys.argv) != 5:
        print("usage: run_stdin_cancel.py MUC LIBS ENTRY WORK", file=sys.stderr)
        return 2
    muc, libs, entry, work = (pathlib.Path(arg) for arg in sys.argv[1:])
    work.mkdir(parents=True, exist_ok=True)
    exe = work / ("stdin_cancel.exe" if sys.platform == "win32" else "stdin_cancel")
    build = subprocess.run(
        [str(muc), "-I", str(libs), "build", str(entry), "-o", str(exe)],
        cwd=work,
        capture_output=True,
        text=True,
        timeout=120,
    )
    if build.returncode != 0:
        print("build failed:", build.stdout, build.stderr, file=sys.stderr)
        return 1
    proc = subprocess.Popen(
        [str(exe)],
        cwd=work,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    time.sleep(0.6)
    assert proc.stdin is not None
    proc.stdin.write(b"HELLO\n")
    proc.stdin.close()
    out, err = proc.communicate(timeout=20)
    text = out.decode("utf-8", errors="replace")
    sys.stderr.write(err.decode("utf-8", errors="replace"))
    if proc.returncode != 0 or "main got len=5" not in text:
        print(
            f"stdin cancel probe failed (rc={proc.returncode}):\n{text}",
            file=sys.stderr,
        )
        return 1
    print("stdin cancel preserves input ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
