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
    @requires <f>   skip unless the host target supports feature <f> (currently
                    `parallel-para`, i.e. not the sequential para lowering)

Negative cases live in ``tests/regression/errors`` and must fail ``muc --check``.
Their expected files contain one ``@error <DIAG_ID>`` line per required diagnostic.
``@error-exact <DIAG_ID> <N>`` additionally requires exactly ``N`` occurrences
(a zero count asserts that the diagnostic is absent).

Usage:
    python tests/regression/run.py [--filter SUBSTR] [--muc PATH] [--jobs N] [-v]
                                   [--keep-builds]
"""

from __future__ import annotations

import argparse
import os
import shutil
import signal
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
CASES = HERE / "cases"
EXPECTED = HERE / "expected"
ERRORS = HERE / "errors"
ERRORS_EXPECTED = HERE / "errors_expected"
BUILD_ROOT = ROOT / "build" / "regression"

# The compiler writes progress/status lines to stdout; they are not program output.
COMPILER_PREFIXES = ("+ ", "ok: ")
# A single case covers compiling, linking, and running in one budget. Large pending-lowering
# cases take well over two minutes on shared Windows runners, so keep enough headroom.
RUN_TIMEOUT = 300


def default_muc() -> Path:
    name = "muc.exe" if os.name == "nt" else "muc"
    return ROOT / "build" / name


def parse_expected(path: Path) -> tuple[str, int, list[str], list[str]]:
    text = path.read_text(encoding="utf-8")
    body: list[str] = []
    exit_code = 0
    extra: list[str] = []
    requires: list[str] = []
    for line in text.splitlines():
        if line.startswith("@exit "):
            status = line[len("@exit ") :].strip()
            if status == "abort":
                exit_code = 3 if os.name == "nt" else 128 + signal.SIGABRT
            else:
                exit_code = int(status)
        elif line.startswith("@requires "):
            requires.extend(line[len("@requires ") :].split())
        elif line.startswith("@ "):
            extra.extend(line[2:].split())
        else:
            body.append(line)
    stdout = "\n".join(body)
    if body:
        stdout += "\n"
    return stdout, exit_code, extra, requires


def compiler_features(muc: Path) -> set[str]:
    """Derive the host-target feature set from ``muc --dump-target``."""
    try:
        proc = subprocess.run([str(muc), "--dump-target"], capture_output=True, text=True,
                              timeout=30)
    except (OSError, subprocess.TimeoutExpired):
        return set()
    if proc.returncode != 0:
        return set()
    facts: dict[str, str] = {}
    for line in proc.stdout.splitlines():
        name, _, value = line.strip().partition(" ")
        if name in ("os", "arch"):
            facts[name] = value.strip()
    features: set[str] = set()
    arch = facts.get("arch")
    os_name = facts.get("os")
    if (arch == "x86_64" and os_name in ("windows", "linux")) or (
        arch == "aarch64" and os_name in ("linux", "macos")
    ):
        features.add("parallel-para")
    if facts.get("os"):
        features.add(facts["os"])
    return features


def program_stdout(raw: str) -> str:
    lines = [line for line in raw.splitlines() if not line.startswith(COMPILER_PREFIXES)]
    out = "\n".join(lines)
    if lines:
        out += "\n"
    return out


def run_capture(cmd: list[str], timeout: int,
                cwd: Path | None = None) -> tuple[int, bytes, bytes]:
    """Run ``cmd``; on timeout kill the whole tree so an inherited stdio pipe cannot hang us.

    ``muc --run`` spawns the built program as a grandchild. Killing only the direct child
    leaves that program holding the pipe open, so ``communicate`` would wait forever.
    """
    if os.name == "nt":
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                cwd=cwd,
                                creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
    else:
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                cwd=cwd, start_new_session=True)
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


def use_utf8_streams() -> None:
    """Keep a legacy Windows code page from turning a failure report into a crash.

    Diagnostics can carry bytes that do not decode as UTF-8; they are replaced with U+FFFD,
    which a GBK console then refuses to encode, so printing the failing case raised
    ``UnicodeEncodeError`` and hid the real failure.
    """
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8", errors="replace")
        except (AttributeError, ValueError):
            pass


def run_case(muc: Path, libs: Path, name: str, entry: Path, include_dir: Path | None,
             expected: Path, verbose: bool, workdir: Path, eh: str | None = None,
             release: bool = False) -> tuple[bool, list[str]]:
    """Return (passed, report lines).

    The report is buffered instead of printed so concurrent runs can emit it in case order.
    """
    want, want_exit, extra, _ = parse_expected(expected)
    exe = workdir / (name + (".exe" if os.name == "nt" else ""))
    cmd = [str(muc), "-I", str(libs)]
    if include_dir is not None:
        # Directory cases may `use` sibling units (``pkg/sub.mu`` maps to ``use pkg.sub``).
        cmd += ["-I", str(include_dir)]
    cmd += ["build", str(entry), "-o", str(exe), "--run", *extra]
    if eh is not None:
        cmd.append(f"--eh={eh}")
    if release:
        cmd.append("--release")
    case_dir = workdir / "cases" / name
    case_dir.mkdir(parents=True, exist_ok=True)
    try:
        returncode, stdout_bytes, stderr_bytes = run_capture(cmd, RUN_TIMEOUT, cwd=case_dir)
    except subprocess.TimeoutExpired:
        return False, [f"FAIL {name}: timed out after {RUN_TIMEOUT}s"]

    stdout = stdout_bytes.decode("utf-8", errors="replace")
    stderr = stderr_bytes.decode("utf-8", errors="replace")
    got = program_stdout(stdout)
    ok = got == want and returncode == want_exit
    if ok:
        return True, [f"PASS {name}"]

    lines = [f"FAIL {name} (exit {returncode}, want {want_exit})"]
    if verbose or got != want:
        lines += ["--- expected ---", want.rstrip("\n"), "--- actual ---", got.rstrip("\n")]
        if stderr.strip():
            lines += ["--- stderr ---", stderr.rstrip("\n")]
    return False, lines


def parse_error_expected(path: Path) -> tuple[list[str], list[str], list[tuple[str, int]]]:
    tokens: list[str] = []
    requires: list[str] = []
    exact: list[tuple[str, int]] = []
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("@error "):
            token = line[len("@error ") :].strip()
            if token and token not in tokens:
                tokens.append(token)
        elif line.startswith("@error-exact "):
            parts = line[len("@error-exact ") :].split()
            if len(parts) == 2 and parts[0]:
                # A zero count asserts absence and must not become a required diagnostic.
                if int(parts[1]) != 0 and parts[0] not in tokens:
                    tokens.append(parts[0])
                exact.append((parts[0], int(parts[1])))
        elif line.startswith("@requires "):
            requires.extend(line[len("@requires ") :].split())
    return tokens, requires, exact


def run_error_case(muc: Path, libs: Path, name: str, entry: Path, include_dir: Path | None,
                   expected: Path, verbose: bool) -> bool:
    want, _, exact = parse_error_expected(expected)
    if not want:
        return False, [f"FAIL {name}: no @error marker in {expected}"]
    cmd = [str(muc), "-I", str(libs)]
    if include_dir is not None:
        cmd += ["-I", str(include_dir)]
    cmd += ["--check", str(entry)]
    try:
        returncode, stdout_bytes, stderr_bytes = run_capture(cmd, RUN_TIMEOUT)
    except subprocess.TimeoutExpired:
        return False, [f"FAIL {name}: timed out after {RUN_TIMEOUT}s"]
    output = (stdout_bytes + stderr_bytes).decode("utf-8", errors="replace")
    missing = [token for token in want if token not in output]
    wrong_counts = [
        f"{token} (got {output.count(token)}, want {count})"
        for token, count in exact
        if output.count(token) != count
    ]
    ok = returncode != 0 and not missing and not wrong_counts
    if ok:
        return True, [f"PASS {name}"]
    if wrong_counts:
        missing = missing + wrong_counts
    lines = [f"FAIL {name} (exit {returncode}, missing {missing})"]
    if verbose or missing:
        lines += ["--- diagnostics ---", output.rstrip("\n")]
    return False, lines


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
    parser.add_argument("--jobs", type=int, default=0,
                        help="run cases concurrently (default 0 = one worker per CPU)")
    parser.add_argument("--keep-builds", action="store_true",
                        help="keep the per-run output directory for inspection")
    args = parser.parse_args()
    use_utf8_streams()
    if args.jobs == 0:
        args.jobs = max(1, os.cpu_count() or 1)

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

    # A run owns its output directory: `ctest -j` starts the default and the pending
    # lowering suites at the same time, and both used to write the same executables into
    # ``build/regression``, so each overwrote the other's files mid-run.
    mode = args.eh or "default"
    workdir = BUILD_ROOT / f"{mode}-{os.getpid()}"
    shutil.rmtree(workdir, ignore_errors=True)
    workdir.mkdir(parents=True, exist_ok=True)

    features = compiler_features(args.muc)

    # Cases are independent — each builds its own executable under ``workdir`` and reads
    # only its own output — so they can run concurrently. Results are still reported in
    # declaration order, which keeps a failure list stable between runs.
    def skip_lines(name: str, missing: list[str]) -> list[str]:
        return [f"SKIP {name} (requires {', '.join(missing)})"]

    def execute(job: tuple[str, Path, Path | None, bool]) -> tuple[str, list[str]]:
        name, entry, include_dir, is_error = job
        if is_error:
            expected = ERRORS_EXPECTED / (name + ".txt")
            if not expected.is_file():
                return "fail", [f"FAIL {name}: missing {expected}"]
            _, requires, _ = parse_error_expected(expected)
            missing = [feature for feature in requires if feature not in features]
            if missing:
                return "skip", skip_lines(name, missing)
            ok, lines = run_error_case(args.muc, args.libs, name, entry, include_dir, expected,
                                       args.verbose)
        else:
            expected = EXPECTED / (name + ".txt")
            if not expected.is_file():
                return "fail", [f"FAIL {name}: missing {expected}"]
            _, _, _, requires = parse_expected(expected)
            missing = [feature for feature in requires if feature not in features]
            if missing:
                return "skip", skip_lines(name, missing)
            ok, lines = run_case(args.muc, args.libs, name, entry, include_dir, expected,
                                 args.verbose, workdir, args.eh, args.release)
        return ("pass" if ok else "fail"), lines

    jobs = [(n, e, i, False) for n, e, i in cases]
    jobs += [(n, e, i, True) for n, e, i in errors]

    passed = 0
    skipped = 0
    failed = 0
    try:
        if args.jobs > 1:
            with ThreadPoolExecutor(max_workers=args.jobs) as pool:
                futures = [pool.submit(execute, job) for job in jobs]
                results = [future.result() for future in futures]
        else:
            results = [execute(job) for job in jobs]
        for status, lines in results:
            for line in lines:
                print(line)
            if status == "pass":
                passed += 1
            elif status == "skip":
                skipped += 1
            else:
                failed += 1
    finally:
        if args.keep_builds:
            print(f"\nbuilds kept in {workdir}", file=sys.stderr)
        else:
            shutil.rmtree(workdir, ignore_errors=True)

    total = len(cases) + len(errors)
    if skipped:
        print(f"\n{passed}/{total} passed, {skipped} skipped")
    else:
        print(f"\n{passed}/{total} passed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
