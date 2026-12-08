#!/usr/bin/env python3
"""Merge per-platform staged units into one source tree with deduplicated #if arms.

Declarations that are identical on every platform are emitted once. Only the
platform-specific declarations stay inside `#if` arms, so a unit's shared C99
surface is not repeated three times. Each element (a declaration or a
multi-line construct such as a struct) is kept whole: a struct whose fields
differ stays in the arms instead of being split.

The merge is verified by re-evaluating each platform arm from the merged file
and comparing it with the original input arm; `--rewrite-libs` refuses to
write a unit that does not round-trip.
"""

from __future__ import annotations

import argparse
import sys
from collections import Counter
from pathlib import Path

HERE = Path(__file__).resolve().parent
PLATFORMS = ("Windows", "Linux", "MacOS")


def split_arm(path: Path, os_name: str) -> tuple[list[str], list[str]]:
    """Split a single-platform staged unit into its header and one arm body."""
    lines = path.read_text(encoding="utf-8").splitlines()
    marker = "#if target_os == TargetOS.%s {" % os_name
    start = next((i for i, line in enumerate(lines) if line.startswith(marker)), None)
    if start is None:
        raise SystemExit("no %s arm in %s" % (os_name, path))
    body: list[str] = []
    depth = 0
    for line in lines[start + 1:]:
        if depth == 0 and line == "}":
            break
        body.append(line)
        depth += line.count("{") - line.count("}")
    return lines[:start], body


def split_full(path: Path) -> tuple[list[str], list[str]]:
    """Split a single-platform unit (defs) into its header and body."""
    lines = path.read_text(encoding="utf-8").splitlines()
    for index, line in enumerate(lines):
        if line.startswith("use std.comptime;"):
            return lines[: index + 2], lines[index + 2:]
    for index, line in enumerate(lines):
        if line.startswith("public unit;"):
            return lines[: index + 2], lines[index + 2:]
    raise SystemExit("no unit header in " + str(path))


def split_header(lines: list[str]) -> tuple[list[str], int]:
    """Return the unit header and the index of the first body line.

    The header ends after the last `use` declaration, not at the first `#if`:
    after deduplication, platform-independent declarations also sit before the
    first arm.
    """
    last_use = max((i for i, line in enumerate(lines) if line.startswith("use ")),
                   default=-1)
    if last_use < 0:
        raise SystemExit("no unit header")
    end = last_use + 1
    if end < len(lines) and not lines[end].strip():
        end += 1
    return lines[:end], end


def split_elements(body: list[str]) -> list[list[str]]:
    """Split an arm body into whole top-level elements.

    Comments above a declaration stay with it. A brace that opens a struct or a
    method keeps its closing brace inside the same element, so platform
    differences never cut a construct in half.
    """
    elements: list[list[str]] = []
    current: list[str] = []
    depth = 0
    for line in body:
        stripped = line.strip()
        if not current:
            if not stripped:
                continue
            current = [line]
            depth = line.count("{") - line.count("}")
            if depth == 0 and (stripped.endswith(";") or stripped.endswith("}")):
                elements.append(current)
                current = []
            continue
        current.append(line)
        depth += line.count("{") - line.count("}")
        if depth <= 0:
            elements.append(current)
            current = []
    if current:
        elements.append(current)
    return elements


def _normalized(element: list[str]) -> str:
    # Indentation is not semantic in Mulan; ignore it so common declarations still
    # match after being dedented to the unit's top level.
    return "\n".join(line.strip() for line in element if line.strip())


def _reindent(element: list[str], target: int) -> list[str]:
    """Shift an element so its first code line starts at `target` spaces.

    Relative nesting is preserved and no non-blank line is left shallower than
    the target, which also repairs comment lines that were generated at column
    zero inside an otherwise indented arm.
    """
    code_indent = None
    for line in element:
        stripped = line.strip()
        if stripped and not stripped.startswith("//"):
            code_indent = len(line) - len(line.lstrip())
            break
    if code_indent is None:
        first = next((line for line in element if line.strip()), "")
        code_indent = len(first) - len(first.lstrip())
    shift = target - code_indent
    out: list[str] = []
    for line in element:
        if not line.strip():
            out.append(line)
            continue
        indent = len(line) - len(line.lstrip()) + shift
        if indent < target:
            indent = target
        out.append(" " * indent + line.lstrip())
    return out


def merge_arms(header: list[str], order: list[str], bodies: dict[str, list[str]],
               os_error: str | None) -> list[str]:
    """Emit elements shared by every platform once; keep the rest in #if arms.

    Declarations are order-independent in Mulan, so shared elements are emitted
    first (in the base arm's order) and each platform's unique elements follow
    inside one #if group. The round-trip check compares multisets, which is the
    invariant that matters for a declaration list.
    """
    sequences = {name: split_elements(bodies[name]) for name in order}
    normalized = {name: [_normalized(e) for e in seq] for name, seq in sequences.items()}
    counts = [Counter(normalized[name]) for name in order]
    common_count: Counter[str] = Counter()
    for key in counts[0]:
        count = min(counter[key] for counter in counts)
        if count:
            common_count[key] = count

    out = list(header)
    used: Counter[str] = Counter()
    for element, key in zip(sequences[order[0]], normalized[order[0]]):
        if used[key] < common_count[key]:
            out.extend(_reindent(element, 0))
            used[key] += 1

    remaining: dict[str, list[list[str]]] = {}
    for name in order:
        seen: Counter[str] = Counter()
        kept: list[list[str]] = []
        for element, key in zip(sequences[name], normalized[name]):
            if seen[key] < common_count[key]:
                seen[key] += 1
            else:
                kept.append(element)
        remaining[name] = kept

    if any(remaining.values()):
        if out and out[-1].strip():
            out.append("")
        out.append("#if target_os == TargetOS.%s {" % order[0])
        for element in remaining[order[0]]:
            out.extend(_reindent(element, 4))
        out.append("}")
        for name in order[1:]:
            out.append("#elif target_os == TargetOS.%s {" % name)
            for element in remaining[name]:
                out.extend(_reindent(element, 4))
            out.append("}")
        if os_error:
            out.append("#else {")
            out.append('    #error "%s"' % os_error)
            out.append("}")
        out.append("")
    return out


def evaluate_arm(lines: list[str], os_name: str, header_len: int) -> list[str]:
    """Select one platform's text from a merged (possibly deduplicated) unit."""
    out: list[str] = []
    in_arm = False
    selected = False
    depth = 0
    for line in lines[header_len:]:
        if line.startswith("#if target_os == TargetOS.") and line.endswith(" {"):
            in_arm = True
            selected = line.startswith("#if target_os == TargetOS.%s {" % os_name)
            depth = 0
            continue
        if line.startswith("#elif target_os == TargetOS.") and line.endswith(" {"):
            in_arm = True
            selected = line.startswith("#elif target_os == TargetOS.%s {" % os_name)
            depth = 0
            continue
        if line.startswith("#else {"):
            in_arm = True
            selected = False
            depth = 0
            continue
        if not in_arm:
            out.append(line)
            continue
        if line == "}" and depth == 0:
            in_arm = False
            continue
        depth += line.count("{") - line.count("}")
        if selected:
            out.append(line)
    return out


def verify_round_trip(merged: list[str], header_len: int, order: list[str],
                      bodies: dict[str, list[str]]) -> None:
    for name in order:
        expected = Counter(_normalized(e) for e in split_elements(bodies[name]))
        got = Counter(_normalized(e) for e in
                      split_elements(evaluate_arm(merged, name, header_len)))
        if expected != got:
            raise SystemExit("merge round-trip failed for %s" % name)


def rewrite_libs(libs: Path, os_error: str) -> int:
    count = 0
    for path in sorted(libs.glob("*.mu")):
        lines = path.read_text(encoding="utf-8").splitlines()
        header, header_len = split_header(lines)
        bodies = {name: evaluate_arm(lines, name, header_len) for name in PLATFORMS}
        merged = merge_arms(header, list(PLATFORMS), bodies,
                            "cstd.%s: %s" % (path.stem, os_error))
        verify_round_trip(merged, len(header), list(PLATFORMS), bodies)
        path.write_text("\n".join(merged) + "\n", encoding="utf-8", newline="\n")
        count += 1
    return count


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--windows", default=str(HERE / "out" / "windows" / "cstd"))
    parser.add_argument("--linux", default=str(HERE / "out" / "linux" / "cstd"))
    parser.add_argument("--macos", default=str(HERE / "out" / "macos" / "cstd"))
    parser.add_argument("--out", default=str(HERE / "out" / "merged" / "cstd"))
    parser.add_argument("--os-error", default="no arm for this target")
    parser.add_argument("--rewrite-libs", metavar="DIR",
                        help="deduplicate the committed units in DIR in place")
    args = parser.parse_args()

    if args.rewrite_libs:
        count = rewrite_libs(Path(args.rewrite_libs), args.os_error)
        print("rewrote %d units in %s" % (count, args.rewrite_libs))
        return 0

    windows = Path(args.windows)
    linux = Path(args.linux)
    macos = Path(args.macos)
    has_macos = (macos / "defs.mu").exists()
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)

    order = ["Windows", "Linux"] + (["MacOS"] if has_macos else [])
    for path in sorted(windows.glob("*.mu")):
        linux_path = linux / path.name
        if not linux_path.exists():
            raise SystemExit("missing Linux unit: " + str(linux_path))
        macos_path = macos / path.name
        if has_macos and not macos_path.exists():
            raise SystemExit("missing macOS unit: " + str(macos_path))
        if path.name == "defs.mu":
            header, win_body = split_full(path)
            linux_body = split_full(linux_path)[1]
            macos_body = split_full(macos_path)[1] if has_macos else []
        else:
            header, win_body = split_arm(path, "Windows")
            linux_body = split_arm(linux_path, "Linux")[1]
            macos_body = split_arm(macos_path, "MacOS")[1] if has_macos else []
        bodies = {"Windows": win_body, "Linux": linux_body}
        if has_macos:
            bodies["MacOS"] = macos_body
        merged = merge_arms(header, order, bodies,
                            "cstd.%s: %s" % (path.stem, args.os_error))
        verify_round_trip(merged, len(header), order, bodies)
        (out / path.name).write_text("\n".join(merged) + "\n", encoding="utf-8",
                                     newline="\n")

    print("merged %d units into %s" % (len(list(out.glob('*.mu'))), out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
