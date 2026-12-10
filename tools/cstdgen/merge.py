#!/usr/bin/env python3
"""Merge per-target staged units into one source tree with deduplicated #if arms.

A target is a (OS, architecture) pair: the platform probe records the real ABI
of the compiler it runs on, and a few units (defs, fenv) genuinely differ
between x86_64 and AArch64 glibc. Declarations that are identical on every
target are emitted once; only target-specific declarations stay inside `#if`
arms. OS-level arms are grouped, and an OS whose architectures disagree grows a
nested `#if target_arch == TargetArch.X` arm. Each element (a declaration or a
multi-line construct such as a struct) is kept whole: a struct whose fields
differ stays in the arms instead of being split.

The merge is verified by re-evaluating each target arm from the merged file and
comparing it with the original input arm; `--rewrite-libs` refuses to write a
unit that does not round-trip.
"""

from __future__ import annotations

import argparse
import re
import sys
from collections import Counter
from pathlib import Path

HERE = Path(__file__).resolve().parent
VARIANTS = (
    ("Windows", "X86_64"),
    ("Linux", "X86_64"),
    ("Linux", "AArch64"),
    ("MacOS", "AArch64"),
)
# Committed arms are generated on a specific machine; anything else is a missing
# arm rather than a silently wrong ABI.
OS_RE = re.compile(
    r"#(?:if|elif) target_os == TargetOS\.(\w+)"
    r"(?: and target_arch == TargetArch\.(\w+))? \{$")
ARCH_RE = re.compile(r"#(?:if|elif) target_arch == TargetArch\.(\w+) \{$")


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


def _deduplicate(sequences: dict[tuple[str, str], list[list[str]]],
                 order: list[tuple[str, str]]
                 ) -> tuple[list[list[str]], dict[tuple[str, str], list[list[str]]]]:
    """Split elements shared by every variant from each variant's remainder."""
    normalized = {name: [_normalized(e) for e in sequences[name]] for name in order}
    counts = [Counter(normalized[name]) for name in order]
    common: Counter[str] = Counter()
    for key in counts[0]:
        count = min(counter[key] for counter in counts)
        if count:
            common[key] = count

    shared: list[list[str]] = []
    used: Counter[str] = Counter()
    for element, key in zip(sequences[order[0]], normalized[order[0]]):
        if used[key] < common[key]:
            shared.append(element)
            used[key] += 1

    remaining: dict[tuple[str, str], list[list[str]]] = {}
    for name in order:
        seen: Counter[str] = Counter()
        kept: list[list[str]] = []
        for element, key in zip(sequences[name], normalized[name]):
            if seen[key] < common[key]:
                seen[key] += 1
            else:
                kept.append(element)
        remaining[name] = kept
    return shared, remaining


def merge_arms(header: list[str], variants: list[tuple[str, str]],
               bodies: dict[tuple[str, str], list[str]],
               os_error: str | None) -> list[str]:
    """Emit elements shared by every target once; keep the rest in #if arms.

    Declarations are order-independent in Mulan, so shared elements are emitted
    first (in the base target's order) and each OS keeps its unique elements in
    one `#if` group. An OS whose architectures disagree emits a nested
    `#if target_arch` chain; identical architecture bodies collapse to a plain
    OS arm. The round-trip check compares multisets, which is the invariant that
    matters for a declaration list.
    """
    sequences = {name: split_elements(bodies[name]) for name in variants}
    shared, remaining = _deduplicate(sequences, list(variants))

    out = list(header)
    for element in shared:
        out.extend(_reindent(element, 0))

    groups: dict[str, list[tuple[str, str]]] = {}
    for variant in variants:
        groups.setdefault(variant[0], []).append(variant)

    if any(remaining.values()):
        if out and out[-1].strip():
            out.append("")
        first = True
        for os_name, os_variants in groups.items():
            cond = "target_os == TargetOS.%s" % os_name
            if len(os_variants) == 1 and os_variants[0][1]:
                cond += " and target_arch == TargetArch.%s" % os_variants[0][1]
            out.append("#%s %s {" % ("if" if first else "elif", cond))
            first = False
            if len(os_variants) == 1:
                for element in remaining[os_variants[0]]:
                    out.extend(_reindent(element, 4))
            else:
                arch_sequences = {v: remaining[v] for v in os_variants}
                os_shared, os_remaining = _deduplicate(arch_sequences, os_variants)
                for element in os_shared:
                    out.extend(_reindent(element, 4))
                if any(os_remaining.values()):
                    arch_first = True
                    for variant in os_variants:
                        out.append("    #%s target_arch == TargetArch.%s {" % (
                            "if" if arch_first else "elif", variant[1]))
                        arch_first = False
                        for element in os_remaining[variant]:
                            out.extend(_reindent(element, 8))
                        out.append("    }")
                    if os_error:
                        out.append("    #else {")
                        out.append('        #error "%s"' % os_error)
                        out.append("    }")
            out.append("}")
        if os_error:
            out.append("#else {")
            out.append('    #error "%s"' % os_error)
            out.append("}")
        out.append("")
    return out


def _evaluate_arch_chain(body: list[str], arch_name: str,
                         os_error: str | None) -> list[str]:
    """Select one architecture from a nested `#if target_arch` chain."""
    out: list[str] = []
    index = 0
    while index < len(body):
        line = body[index]
        match = ARCH_RE.match(line.strip())
        if match is None:
            out.append(line)
            index += 1
            continue
        branches: list[tuple[str | None, list[str]]] = []
        condition: str | None = match.group(1)
        current: list[str] = []
        depth = 0
        index += 1
        while index < len(body):
            nested = body[index]
            stripped = nested.strip()
            nested_match = ARCH_RE.match(stripped)
            if depth == 0 and nested_match is not None:
                branches.append((condition, current))
                condition = nested_match.group(1)
                current = []
                index += 1
                continue
            if depth == 0 and stripped == "#else {":
                branches.append((condition, current))
                condition = None
                current = []
                index += 1
                continue
            if depth == 0 and stripped == "}":
                branches.append((condition, current))
                index += 1
                # Another branch of the same chain follows the closing brace.
                look = index
                while look < len(body) and not body[look].strip():
                    look += 1
                if look < len(body) and (ARCH_RE.match(body[look].strip()) or
                                         body[look].strip() == "#else {"):
                    continue
                break
            current.append(nested)
            depth += nested.count("{") - nested.count("}")
            index += 1
        else:
            raise SystemExit("unterminated target_arch arm")
        chosen = next((lines for cond, lines in branches if cond == arch_name), None)
        if chosen is None:
            raise SystemExit(os_error or "no arm for this target")
        out.extend(chosen)
    return out


def evaluate_unit(lines: list[str], header_len: int, os_name: str,
                  arch_name: str, os_error: str | None = None) -> list[str]:
    """Select one target's text from a merged (possibly deduplicated) unit."""
    out: list[str] = []
    selected_body: list[str] | None = None
    in_arm = False
    selected = False
    depth = 0
    for line in lines[header_len:]:
        stripped = line.strip()
        match = OS_RE.match(stripped)
        if match is not None and not in_arm:
            in_arm = True
            selected = (match.group(1) == os_name and
                        (match.group(2) is None or match.group(2) == arch_name))
            depth = 0
            selected_body = []
            continue
        if stripped == "#else {" and not in_arm:
            in_arm = True
            selected = False
            depth = 0
            selected_body = []
            continue
        if in_arm:
            if stripped == "}" and depth == 0:
                in_arm = False
                if selected and selected_body is not None:
                    out.extend(_evaluate_arch_chain(selected_body, arch_name, os_error))
                selected_body = None
                continue
            if selected:
                selected_body.append(line)
            depth += line.count("{") - line.count("}")
            continue
        out.append(line)
    return out


def verify_round_trip(merged: list[str], header_len: int,
                      variants: list[tuple[str, str]],
                      bodies: dict[tuple[str, str], list[str]],
                      os_error: str | None = None) -> None:
    for variant in variants:
        expected = Counter(_normalized(e) for e in split_elements(bodies[variant]))
        got = Counter(_normalized(e) for e in
                      split_elements(evaluate_unit(merged, header_len, variant[0],
                                                   variant[1], os_error)))
        if expected != got:
            raise SystemExit("merge round-trip failed for %s/%s" % variant)


def rewrite_libs(libs: Path, os_error: str) -> int:
    count = 0
    for path in sorted(libs.glob("*.mu")):
        lines = path.read_text(encoding="utf-8").splitlines()
        header, header_len = split_header(lines)
        bodies = {variant: evaluate_unit(lines, header_len, variant[0], variant[1],
                                         os_error)
                  for variant in VARIANTS}
        merged = merge_arms(header, list(VARIANTS), bodies,
                            "cstd.%s: %s" % (path.stem, os_error))
        verify_round_trip(merged, len(header), list(VARIANTS), bodies, os_error)
        path.write_text("\n".join(merged) + "\n", encoding="utf-8", newline="\n")
        count += 1
    return count


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--windows", default=str(HERE / "out" / "windows" / "cstd"))
    parser.add_argument("--linux", default=str(HERE / "out" / "linux" / "cstd"),
                        help="Linux x86_64 staged units")
    parser.add_argument("--linux-aarch64", default=str(HERE / "out" / "linux-aarch64" / "cstd"),
                        help="Linux AArch64 staged units")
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

    sources = {
        ("Windows", "X86_64"): Path(args.windows),
        ("Linux", "X86_64"): Path(args.linux),
        ("Linux", "AArch64"): Path(args.linux_aarch64),
        ("MacOS", "AArch64"): Path(args.macos),
    }
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    order = list(VARIANTS)
    count = 0
    for path in sorted(sources[order[0]].glob("*.mu")):
        if path.name == "defs.mu":
            header = split_full(path)[0]
            bodies = {variant: split_full(sources[variant] / path.name)[1]
                      for variant in order}
        else:
            header = split_arm(path, "Windows")[0]
            bodies = {variant: split_arm(sources[variant] / path.name, variant[0])[1]
                      for variant in order}
        merged = merge_arms(header, order, bodies,
                            "cstd.%s: %s" % (path.stem, args.os_error))
        verify_round_trip(merged, len(header), order, bodies, args.os_error)
        (out / path.name).write_text("\n".join(merged) + "\n", encoding="utf-8",
                                     newline="\n")
        count += 1

    print("merged %d units into %s" % (count, out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
