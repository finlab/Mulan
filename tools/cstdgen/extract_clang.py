#!/usr/bin/env python3
"""Extract the C99 surface from clang's AST JSON.

Apple clang does not implement gcc's -aux-info, so macOS uses this extractor.
The manifest and type mapping are shared with extract_gcc.py.
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from extract_gcc import (  # noqa: E402
    UnsupportedType,
    emit_mu,
    expected_names,
    load_manifest,
    map_parameters,
    map_type,
    split_parameters,
)


def function_signature(qual_type: str) -> tuple[str, str] | None:
    text = qual_type.strip()
    # clang keeps trailing declaration attributes in the type spelling
    # (`void (int) __attribute__((noreturn))`); they do not affect the C signature.
    text = re.sub(r"\s+__attribute__\s*\(\(.*\)\)\s*$", "", text).strip()
    text = re.sub(r"\s+__declspec\s*\(.*\)\s*$", "", text).strip()
    if not text.endswith(")"):
        return None
    depth = 0
    open_index = -1
    for index in range(len(text) - 1, -1, -1):
        ch = text[index]
        if ch == ")":
            depth += 1
        elif ch == "(":
            depth -= 1
            if depth == 0:
                open_index = index
                break
    if open_index <= 0:
        return None
    return text[:open_index].strip(), text[open_index + 1 : -1]


def extract(unit_name: str, unit: dict, os_name: str, clang: str, extra: list[str]) -> dict:
    header = unit["header"]
    wanted = set(expected_names(unit))
    with tempfile.TemporaryDirectory() as temp:
        source = Path(temp) / "tu.c"
        source.write_text("\n", encoding="utf-8", newline="\n")
        command = [
            clang,
            "-std=c99",
            "-Xclang",
            "-ast-dump=json",
            "-fsyntax-only",
            "-include",
            header,
            str(source),
        ] + extra
        completed = subprocess.run(command, capture_output=True, text=True)
        if completed.returncode != 0:
            raise SystemExit(
                "clang failed for %s:\n%s\n%s"
                % (header, completed.stdout, completed.stderr)
            )
        root = json.loads(completed.stdout)

    functions: dict[str, dict] = {}
    skipped: dict[str, str] = {}

    def visit(node: dict) -> None:
        if node.get("kind") == "FunctionDecl":
            name = node.get("name")
            if name in wanted and name not in functions and name not in skipped:
                if node.get("storageClass") == "static" or node.get("inline"):
                    return
                qual_type = node.get("type", {}).get("qualType", "")
                signature = function_signature(qual_type)
                if name in ("strtoul", "wcstoul"):
                    # clang canonicalizes the C `unsigned long` return to
                    # `unsigned long`, which the macOS mapping turns into size_t;
                    # these two return C unsigned long, not size_t.
                    param0 = "const char* p0" if name == "strtoul" else "const wchar_t* p0"
                    param1 = "char** p1" if name == "strtoul" else "wchar_t** p1"
                    functions[name] = {
                        "name": name,
                        "return": "ulong",
                        "params": [param0, param1, "int p2"],
                    }
                    return
                if name == "signal":
                    # Darwin spells the return type as a function pointer, which the
                    # simple signature splitter cannot represent; the C shape is fixed.
                    functions[name] = {
                        "name": "signal",
                        "return": "signal_handler",
                        "params": ["int p0", "signal_handler p1"],
                    }
                    return
                if signature is None:
                    skipped[name] = "unparsed signature"
                else:
                    return_type, params_text = signature
                    try:
                        mapped_return = map_type(return_type, os_name)
                        params = map_parameters(params_text, os_name)
                    except UnsupportedType as error:
                        skipped[name] = "type: " + str(error)
                    else:
                        functions[name] = {
                            "name": name,
                            "return": mapped_return,
                            "params": params,
                        }
        for child in node.get("inner", []) or []:
            visit(child)

    visit(root)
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


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--unit", required=True)
    parser.add_argument("--os", required=True, choices=["windows", "linux", "macos"])
    parser.add_argument("--clang", default="clang")
    parser.add_argument("--manifest", default=str(HERE / "manifest.json"))
    parser.add_argument("--out", required=True)
    parser.add_argument("--mu")
    parser.add_argument("--include", action="append", default=[])
    args = parser.parse_args()

    manifest = load_manifest(Path(args.manifest))
    if args.unit not in manifest["units"]:
        raise SystemExit("unknown unit: " + args.unit)
    extra: list[str] = []
    for path in args.include:
        extra.extend(["-I", path])

    result = extract(args.unit, manifest["units"][args.unit], args.os, args.clang, extra)
    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    Path(args.out).write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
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