#!/usr/bin/env python3
"""Run the current-spec regression corpus.

Cases live in ``tests/regression/cases`` and their expected stdout in
``tests/regression/expected``. Each case is compiled and run through ``muc``;
the runner strips the compiler's own status lines before comparing.

Expected files support two marker lines (stripped before comparison):

    @exit <code>   require the program to exit with <code> (default 0)
    @exit abort    require the platform's abort status as reported by muc --run
    @ <args>        extra arguments appended to ``muc build`` (for example
                    ``@ --bounds=off``)

Negative cases live in ``tests/regression/errors`` and must fail ``muc --check``.
Their expected files contain one ``@error <DIAG_ID>`` line per required diagnostic.

Usage:
    python tests/regression/run.py [--filter SUBSTR] [--muc PATH] [-v]
"""

from __future__ import annotations

import argparse
import os
import signal
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
CASES = HERE / "cases"
EXPECTED = HERE / "expected"
ERRORS = HERE / "errors"
ERRORS_EXPECTED = HERE / "errors_expected"
BUILD = ROOT / "build" / "regression"

# The compiler writes progress/status lines to stdout; they are not program output.
COMPILER_PREFIXES = ("+ ", "ok: ")
RUN_TIMEOUT = 120


def default_muc() -> Path:
    name = "muc.exe" if os.name == "nt" else "muc"
    return ROOT / "build" / name


def parse_expected(path: Path) -> tuple[str, int, list[str]]:
    text = path.read_text(encoding="utf-8")
    body: list[str] = []
    exit_code = 0
    extra: list[str] = []
    for line in text.splitlines():
        if line.startswith("@exit "):
            status = line[len("@exit ") :].strip()
            if status == "abort":
                exit_code = 3 if os.name == "nt" else 128 + signal.SIGABRT
            else:
                exit_code = int(status)
        elif line.startswith("@ "):
            extra.extend(line[2:].split())
        else:
            body.append(line)
    stdout = "\n".join(body)
    if body:
        stdout += "\n"
    return stdout, exit_code, extra


def program_stdout(raw: str) -> str:
    lines = [line for line in raw.splitlines() if not line.startswith(COMPILER_PREFIXES)]
    out = "\n".join(lines)
    if lines:
        out += "\n"
    return out


def run_capture(cmd: list[str], timeout: int) -> tuple[int, bytes, bytes]:
    """Run ``cmd``; on timeout kill the whole tree so an inherited stdio pipe cannot hang us.

    ``muc --run`` spawns the built program as a grandchild. Killing only the direct child
    leaves that program holding the pipe open, so ``communicate`` would wait forever.
    """
    if os.name == "nt":
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
    else:
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                start_new_session=True)
    try:
        out, err = proc.communicate(timeout=timeout)
        return proc.returncode, out, err
    except subprocess.TimeoutExpired:
        if os.name == "nt":
            subprocess.run(["taskkill", "/F", "/T", "/PID", str(proc.pid)],
                           capture_output=True)
        else:
            try:
                os.killpg(os.getpgid(proc.pid), signal.SIGKILL)
            except ProcessLookupError:
                pass
        try:
            proc.communicate(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.communicate()
        raise


def run_case(muc: Path, libs: Path, name: str, entry: Path, include_dir: Path | None,
             expected: Path, verbose: bool, eh: str | None = None,
             release: bool = False) -> bool:
    want, want_exit, extra = parse_expected(expected)
    BUILD.mkdir(parents=True, exist_ok=True)
    exe = BUILD / (name + (".exe" if os.name == "nt" else ""))
    cmd = [str(muc), "-I", str(libs)]
    if include_dir is not None:
        # Directory cases may `use` sibling units (``pkg/sub.mu`` maps to ``use pkg.sub``).
        cmd += ["-I", str(include_dir)]
    cmd += ["build", str(entry), "-o", str(exe), "--run", *extra]
    if eh is not None:
        cmd.append(f"--eh={eh}")
    if release:
        cmd.append("--release")
    try:
        returncode, stdout_bytes, stderr_bytes = run_capture(cmd, RUN_TIMEOUT)
    except subprocess.TimeoutExpired:
        print(f"FAIL {name}: timed out after {RUN_TIMEOUT}s")
        return False

    stdout = stdout_bytes.decode("utf-8", errors="replace")
    stderr = stderr_bytes.decode("utf-8", errors="replace")
    got = program_stdout(stdout)
    ok = got == want and returncode == want_exit
    if ok:
        print(f"PASS {name}")
        return True

    print(f"FAIL {name} (exit {returncode}, want {want_exit})")
    if verbose or got != want:
        print("--- expected ---")
        print(want, end="")
        print("--- actual ---")
        print(got, end="")
        if stderr.strip():
            print("--- stderr ---")
            print(stderr, end="")
    return False


def parse_error_expected(path: Path) -> list[str]:
    tokens: list[str] = []
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("@error "):
            token = line[len("@error ") :].strip()
            if token and token not in tokens:
                tokens.append(token)
    return tokens


def run_error_case(muc: Path, libs: Path, name: str, entry: Path, include_dir: Path | None,
                   expected: Path, verbose: bool) -> bool:
    want = parse_error_expected(expected)
    if not want:
        print(f"FAIL {name}: no @error marker in {expected}")
        return False
    cmd = [str(muc), "-I", str(libs)]
    if include_dir is not None:
        cmd += ["-I", str(include_dir)]
    cmd += ["--check", str(entry)]
    try:
        returncode, stdout_bytes, stderr_bytes = run_capture(cmd, RUN_TIMEOUT)
    except subprocess.TimeoutExpired:
        print(f"FAIL {name}: timed out after {RUN_TIMEOUT}s")
        return False
    output = (stdout_bytes + stderr_bytes).decode("utf-8", errors="replace")
    missing = [token for token in want if token not in output]
    ok = returncode != 0 and not missing
    if ok:
        print(f"PASS {name}")
        return True
    print(f"FAIL {name} (exit {returncode}, missing {missing})")
    if verbose or missing:
        print("--- diagnostics ---")
        print(output, end="")
    return False


def discover_cases() -> list[tuple[str, Path, Path | None]]:
    """Return (name, entry, include_dir).

    A case is either ``cases/<name>.mu`` or a directory ``cases/<name>/`` with an entry
    ``main.mu`` plus any sibling units it uses.
    """
    found: list[tuple[str, Path, Path | None]] = []
    for path in sorted(CASES.iterdir()):
        if path.suffix == ".mu" and path.is_file():
            found.append((path.stem, path, None))
        elif path.is_dir():
            # Prefer <name>.mu so the unit name matches the file stem; fall back to main.mu.
            entry = path / f"{path.name}.mu"
            if not entry.is_file():
                entry = path / "main.mu"
            if entry.is_file():
                found.append((path.name, entry, path))
    return found


def discover_errors() -> list[tuple[str, Path, Path | None]]:
    found: list[tuple[str, Path, Path | None]] = []
    if not ERRORS.is_dir():
        return found
    for path in sorted(ERRORS.iterdir()):
        if path.suffix == ".mu" and path.is_file():
            found.append((path.stem, path, None))
        elif path.is_dir():
            entry = path / f"{path.name}.mu"
            if not entry.is_file():
                entry = path / "main.mu"
            if entry.is_file():
                found.append((path.name, entry, path))
    return found


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--filter", default="", help="only run cases whose stem contains this")
    parser.add_argument("--muc", type=Path, default=default_muc())
    parser.add_argument("--libs", type=Path, default=ROOT / "libs")
    parser.add_argument("--eh", choices=["pending", "unwind", "none"], default=None,
                        help="exception lowering mode passed to muc build")
    parser.add_argument("--release", action="store_true",
                        help="build cases with --release (also disables checked builds)")
    parser.add_argument("-v", "--verbose", action="store_true")
    args = parser.parse_args()

    if not args.muc.is_file():
        print(f"compiler not found: {args.muc}", file=sys.stderr)
        return 2

    cases = discover_cases()
    cases = [c for c in cases if args.filter in c[0]]
    errors = discover_errors()
    errors = [c for c in errors if args.filter in c[0]]
    if not cases and not errors:
        print("no cases matched", file=sys.stderr)
        return 2

    passed = 0
    for name, entry, include_dir in cases:
        expected = EXPECTED / (name + ".txt")
        if not expected.is_file():
            print(f"FAIL {name}: missing {expected}")
            continue
        if run_case(args.muc, args.libs, name, entry, include_dir, expected, args.verbose,
                    args.eh, args.release):
            passed += 1
    for name, entry, include_dir in errors:
        expected = ERRORS_EXPECTED / (name + ".txt")
        if not expected.is_file():
            print(f"FAIL {name}: missing {expected}")
            continue
        if run_error_case(args.muc, args.libs, name, entry, include_dir, expected,
                          args.verbose):
            passed += 1

    total = len(cases) + len(errors)
    print(f"\n{passed}/{total} passed")
    return 0 if passed == total else 1


if __name__ == "__main__":
    raise SystemExit(main())
