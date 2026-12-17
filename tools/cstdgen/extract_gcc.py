#!/usr/bin/env python3
"""Extract the C99 surface of one header from the platform C compiler.

The extraction is deliberately name-driven: ``manifest.json`` lists the C99
symbols each unit owns, so platform extensions (``_s`` functions, POSIX/Windows
extras, MinGW aliases) are never imported by accident.  Types are mapped to
Mulan spellings; declarations that cannot be represented (``va_list``,
``long double``, ``_Complex``) are reported as skipped instead of being
silently mistranslated.

Usage:
  python tools/cstdgen/extract_gcc.py --unit stdio --os windows \
      --gcc C:/msys64/ucrt64/bin/gcc.exe --out tools/cstdgen/out/windows/stdio.json

This is a generator input, not a build step: the committed ``.mu`` files are
the source of truth, and ``check.py`` re-runs the extractor in CI.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent


def load_manifest(path: Path) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def expected_names(unit: dict) -> list[str]:
    names: list[str] = []
    names.extend(unit.get("symbols", []))
    for base in unit.get("bases", []):
        for suffix in unit.get("suffixes", [""]):
            names.append(base + suffix)
    return names


def split_declarations(text: str):
    """Yield (source_path, declaration_text) from gcc -aux-info output."""
    for part in re.split(r"(?=/\* )", text):
        part = " ".join(part.split())
        match = re.match(r"/\* (.*?):(\d+):[A-Za-z]+ \*/ (.*)$", part)
        if not match:
            continue
        yield match.group(1), match.group(3)


def split_parameters(text: str) -> list[str]:
    parts: list[str] = []
    depth = 0
    current = ""
    for ch in text:
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
        if ch == "," and depth == 0:
            parts.append(current.strip())
            current = ""
        else:
            current += ch
    if current.strip():
        parts.append(current.strip())
    return parts


def strip_qualifiers(text: str) -> str:
    text = text.replace("__restrict__", " ").replace("__restrict", " ")
    text = text.replace("restrict", " ")
    # Apple nullability qualifiers appear in clang qualType spellings.
    for qualifier in ("_Nonnull", "_Nullable", "_Null_unspecified", "__nonnull", "__nullable"):
        text = text.replace(qualifier, " ")
    # Keep const in the C signature: cstd bindings expose read-only inputs so
    # const-correct callers can pass `const T*` values (C ABI ignores qualifiers).
    text = re.sub(r"\bvolatile\b", " ", text)
    text = re.sub(r"\b(struct|union|enum)\s+", "", text)
    text = re.sub(r"\s+", " ", text)
    return text.strip()


PRIMITIVES = {
    "signed char": "char",
    "unsigned char": "byte",
    "char": "char",
    "short": "short",
    "short int": "short",
    "signed short": "short",
    "signed short int": "short",
    "unsigned short": "ushort",
    "unsigned short int": "ushort",
    "short unsigned int": "ushort",
    "int": "int",
    "signed": "int",
    "signed int": "int",
    "unsigned": "uint",
    "unsigned int": "uint",
    "long long": "long",
    "long long int": "long",
    "signed long long": "long",
    "signed long long int": "long",
    "unsigned long long": "ulong",
    "unsigned long long int": "ulong",
    "long long unsigned int": "ulong",
    "__int64": "long",
    "unsigned __int64": "ulong",
    "size_t": "size_t",
    "ssize_t": "ssize_t",
    "ptrdiff_t": "ptrdiff_t",
    "wchar_t": "wchar_t",
    "wint_t": "wint_t",
    "time_t": "time_t",
    "clock_t": "clock_t",
    "fpos_t": "fpos_t",
    "mbstate_t": "mbstate_t",
    "div_t": "div_t",
    "ldiv_t": "ldiv_t",
    "lldiv_t": "lldiv_t",
    "FILE": "FILE",
    "__FILE": "FILE",
    "__sFILE": "FILE",
    "__sFILEX": "FILE",
    "__gwchar_t": "wchar_t",
    "__darwin_wint_t": "wint_t",
    "__darwin_wctype_t": "wctype_t",
    "__darwin_wctrans_t": "wctrans_t",
    "__p_sig_fn_t": "signal_handler",
    "__sighandler_t": "signal_handler",
    "__compar_fn_t": "unsafe (const void*, const void*) => int",
    "float": "float",
    "double": "double",
    "_Bool": "bool",
    "bool": "bool",
    "void": "void",
}

LONG_TYPES = {
    "long": "long",
    "long int": "long",
    "signed long": "long",
    "signed long int": "long",
    "unsigned long": "ulong",
    "unsigned long int": "ulong",
    "long unsigned int": "ulong",
}

UNSUPPORTED = {"va_list", "__builtin_va_list", "_Complex", "long double"}


class UnsupportedType(Exception):
    pass


def map_type_list(text: str, os_name: str) -> list[str]:
    """Map a parameter-type list without inventing parameter names.

    Function-pointer types embed a type list, e.g. ``(void*, void*) => int``;
    the outer declaration supplies the name after the whole type.
    """
    params = split_parameters(text)
    if len(params) == 1 and params[0] in ("void", ""):
        return []
    return [map_type(param, os_name) for param in params]


def map_type(text: str, os_name: str) -> str:
    text = strip_qualifiers(text)
    if not text:
        raise UnsupportedType("empty type")
    for token in ("va_list", "__va_list_tag", "__gnuc_va_list", "long double", "_Complex"):
        if token in text:
            raise UnsupportedType(token)

    # Function pointer: RET (*) (ARGS)
    fn = re.match(r"^(.*?)\s*\(\s*\*\s*\)\s*\((.*)\)$", text)
    if fn:
        return_type = map_type(fn.group(1), os_name)
        params = map_type_list(fn.group(2), os_name)
        return "unsafe (" + ", ".join(params) + ") => " + return_type

    pointer = re.match(r"^(.*?)\*\s*(?:const\s*)*$", text)
    if pointer and pointer.group(1).strip():
        return map_type(pointer.group(1), os_name) + "*"

    lowered = text.strip()
    leading_const = False
    while lowered.startswith("const "):
        leading_const = True
        lowered = lowered[len("const ") :].strip()
    while lowered.endswith(" const"):
        leading_const = True
        lowered = lowered[: -len(" const")].strip()
    if lowered in UNSUPPORTED or "long double" in lowered or "_Complex" in lowered:
        raise UnsupportedType(lowered)
    # macOS clang canonicalizes size_t to unsigned long in qualType; keep the
    # C stdlib size_t spelling so the prelude's `usize` sizes stay compatible.
    if os_name == "macos" and lowered in (
        "unsigned long",
        "unsigned long int",
        "long unsigned int",
    ):
        return "size_t"
    if lowered in PRIMITIVES:
        result = PRIMITIVES[lowered]
    elif lowered in LONG_TYPES:
        # C long is 32-bit on Windows and 64-bit on the POSIX targets.  Mulan's
        # `long` is always 64-bit, so spell the Windows variant as `int`/`uint`
        # rather than inventing a parallel `c_long` vocabulary.
        if os_name == "windows":
            result = "int" if LONG_TYPES[lowered] == "long" else "uint"
        else:
            result = LONG_TYPES[lowered]
    # Unknown typedef: keep the name so the generated unit fails loudly at
    # compile time instead of silently using a wrong width.
    elif re.fullmatch(r"[A-Za-z_]\w*", lowered):
        result = lowered
    else:
        raise UnsupportedType(lowered)
    if leading_const:
        return "const " + result
    return result


def map_parameters(text: str, os_name: str) -> list[str]:
    params = split_parameters(text)
    if len(params) == 1 and (params[0] in ("void", "")):
        return []
    mapped: list[str] = []
    for index, param in enumerate(params):
        if param == "...":
            mapped.append("...")
            continue
        mapped.append(map_type(param, os_name) + " p" + str(index))
    return mapped


def parse_declaration(decl: str, os_name: str):
    if not decl.startswith("extern "):
        return None
    body = decl[len("extern ") :].rstrip(";").strip()
    match = re.match(r"^(.*?)\b([A-Za-z_]\w*)\s*\((.*)\)$", body)
    if not match:
        return None
    return_type_text, name, params_text = match.groups()
    try:
        return_type = map_type(return_type_text, os_name)
        params = map_parameters(params_text, os_name)
    except UnsupportedType as error:
        return {"name": name, "skipped": "type: " + str(error)}
    return {"name": name, "return": return_type, "params": params}


def extract(unit_name: str, unit: dict, os_name: str, gcc: str, extra: list[str]) -> dict:
    header = unit["header"]
    wanted = set(expected_names(unit))
    with tempfile.TemporaryDirectory() as temp:
        source = Path(temp) / "tu.c"
        aux = Path(temp) / "aux.txt"
        source.write_text("#include <%s>\n" % header, encoding="utf-8", newline="\n")
        command = [
            gcc,
            "-std=c99",
            "-aux-info",
            str(aux),
            "-fsyntax-only",
            str(source),
        ] + extra
        completed = subprocess.run(command, capture_output=True, text=True)
        if completed.returncode != 0:
            raise SystemExit(
                "gcc failed for %s:\n%s\n%s"
                % (header, completed.stdout, completed.stderr)
            )
        text = aux.read_text(encoding="utf-8", errors="replace")

    functions: dict[str, dict] = {}
    skipped: dict[str, str] = {}
    for path, decl in split_declarations(text):
        parsed = parse_declaration(decl, os_name)
        if parsed is None:
            continue
        name = parsed["name"]
        if name not in wanted:
            continue
        if "skipped" in parsed:
            skipped.setdefault(name, parsed["skipped"])
            continue
        functions.setdefault(name, parsed)

    missing = sorted(wanted - set(functions) - set(skipped))
    return {
        "unit": unit_name,
        "header": header,
        "os": os_name,
        "uses": unit.get("uses", []),
        "functions": [functions[name] for name in sorted(functions)],
        "skipped": [{"name": name, "reason": skipped[name]} for name in sorted(skipped)],
        "missing": missing,
    }


def emit_mu(result: dict) -> str:
    lines = [
        "// generated by tools/cstdgen from <%s> — do not edit" % result["header"],
        "public unit;",
        "",
        "use std.comptime;",
        "use cstd.defs;",
    ]
    for extra_use in result.get("uses", []):
        lines.append("use %s;" % extra_use)
    lines.append("")
    os_name = result["os"]
    guard = {
        "windows": "TargetOS.Windows",
        "linux": "TargetOS.Linux",
        "macos": "TargetOS.MacOS",
    }[os_name]
    lines.append("#if target_os == %s {" % guard)
    types = HERE / "generated" / ("%s.%s.types.mu" % (result["unit"], os_name))
    if types.exists():
        for line in types.read_text(encoding="utf-8").splitlines():
            lines.append(line)
    consts = HERE / "generated" / ("%s.%s.consts.mu" % (result["unit"], os_name))
    if consts.exists():
        for line in consts.read_text(encoding="utf-8").splitlines():
            lines.append(line)
    for function in result["functions"]:
        params = ", ".join(function["params"])
        lines.append("    public extern %s %s(%s);" % (function["return"], function["name"], params))
    manual = HERE / "manual" / ("%s.%s.mu" % (result["unit"], os_name))
    if manual.exists():
        for line in manual.read_text(encoding="utf-8").splitlines():
            lines.append(line)
    lines.append("}")
    lines.append("#else {")
    lines.append(
        '    #error "cstd.%s: generated for %s; regenerate for this target"'
        % (result["unit"], os_name)
    )
    lines.append("}")
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--unit", required=True)
    parser.add_argument("--os", required=True, choices=["windows", "linux", "macos"])
    parser.add_argument("--gcc", default="gcc")
    parser.add_argument("--manifest", default=str(HERE / "manifest.json"))
    parser.add_argument("--out", required=True, help="JSON output path")
    parser.add_argument("--mu", help="optional .mu output path")
    parser.add_argument("--include", action="append", default=[], help="-I for the compiler")
    args = parser.parse_args()

    manifest = load_manifest(Path(args.manifest))
    if args.unit not in manifest["units"]:
        raise SystemExit("unknown unit: " + args.unit)
    extra = []
    for path in args.include:
        extra.extend(["-I", path])

    result = extract(args.unit, manifest["units"][args.unit], args.os, args.gcc, extra)
    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    Path(args.out).write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8", newline="\n")
    if args.mu:
        Path(args.mu).parent.mkdir(parents=True, exist_ok=True)
        Path(args.mu).write_text(emit_mu(result), encoding="utf-8", newline="\n")
    print(
        "%s: %d functions, %d skipped, %d missing"
        % (args.unit, len(result["functions"]), len(result["skipped"]), len(result["missing"]))
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())