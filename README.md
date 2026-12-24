# Mulan

Mulan is a systems programming language that keeps C's low-level power (pointers, manual
memory, the C ABI) and adds modern language facilities on top of it.

This repository contains the compiler, `muc`. It is being rebuilt around the 0.1
architecture; the earlier phase-0 compiler is preserved in the `draft-validation-b306` git
tag for reference only and is not built.

## Status

**Pre-release.** See [`VERSION`](./VERSION) for the current version and build number
(history in [`doc/versions.md`](./doc/versions.md)). The language and standard-library
specifications are still being finalized, and neither source nor binary compatibility is
promised yet.

The compiler works end to end for a growing subset of the language. The regression corpus
contains 667 programs. The [implementation audit](doc/spec-implementation-audit.md) records
the build and test results for Linux x86-64.

Implemented today:

- **Modules and comptime** — `unit`/`use` with visibility, `#if`/`#warning`/`#hint`, and
  build-time defines (`--define`, `is_defined`, `get_define_*`).
- **Functions and generics** — free functions and methods, default arguments,
  non-capturing lambdas and delegates, generic structs/functions/interfaces with
  constraints, and `extend T with I` conformance.
- **Data types** — integers, floats, booleans, characters, `String`, static and dynamic
  arrays, pointers, `enum`, `struct`, `union`, `variant`, `class`, `interface`,
  `Option<T>`/`Result<T, E>` with postfix `?`, and `Weak<T>` handles.
- **Strings** — `String` is a 32-byte immutable UTF-8 value: literals are static, short
  runtime results are stored inline, and longer results share an atomically
  reference-counted owner block.
- **Array shapes** — fixed arrays can nest. A dynamic array of fixed-size rows such as
  `int[][4]` has one runtime-sized dimension.
- **Expressions** — unary/binary/bitwise/shift operators, compound assignment, `++`/`--`,
  operator overloading, numeric widening, explicit `as` conversions, `match` with guards,
  Python-style conditional expressions, and f-strings with format specs.
- **Control flow** — `if`/`else`, `while`, C-style `for`, `for-in` (including `for ref`),
  `break`/`continue`, and `para` statements/expressions.
- **Safety** — always-on bounds checks, null checks, checked signed overflow in debug
  builds (release builds wrap and mask shifts), and `unsafe` blocks that require a
  `// SAFETY:` comment. Runtime failures are catchable `IndexException`,
  `NullReferenceException`, `TypeCastException`, and `ArithmeticException` values.
- **Memory and lifetime** — struct copy/move/drop hooks, `nocopy`/`nomove`,
  reference-counted classes, weak references, `ref`/`const ref` parameters and returns,
  and moved-from tracking. Reference iteration over classes and dynamic arrays uses counted
  runtime borrow guards.
- **Interfaces** — inheritance, default methods, static and `dynamic I` dispatch,
  `is`/`as` casts, interface arrays, and cross-unit conformance.
- **C interop** — `extern` C functions and globals, `c"..."` C strings, and calls into C
  libraries from `unsafe` blocks.
- **Tooling** — `--check`, `--dump-tokens`, `--dump-hir`, `--dump-mir`, `--dump-llvm`,
  HIR/MIR verification, stable diagnostic IDs, and `muc test` (a parallel `test_*.mu` runner).

Not implemented yet:

- parallel execution of `para` (sections currently run sequentially; the fiber runtime is
  pending)
- general borrow checking and guard propagation through library cursor chains
- compound assignment through variant payload projections
- `Self`-based generic constraints
- multi-line f-strings
- cross-target selection (`--target`); `--list-targets` and `--dump-target` work today
- the complete standard library

## Build

Requirements:

- CMake 3.20 or newer and a C++20 toolchain (Windows uses MSYS2 UCRT64: GCC, LLVM, and
  Ninja from the same UCRT64 prefix; Linux/macOS use the system toolchain)
- LLVM 17 or newer with development headers and CMake files
- a host C compiler for linking (`gcc` by default; `--cc` or `MUC_CC` overrides it)

```sh
cmake -S . -B build -DLLVM_DIR=/path/to/llvm/lib/cmake/llvm
cmake --build build
ctest --test-dir build --output-on-failure
```

`LLVM_DIR` can be omitted on Windows when LLVM lives under the standard MSYS2 UCRT64 prefix
(`C:/msys64/ucrt64`); other prefixes are not auto-probed, so pass `-DLLVM_DIR` explicitly if LLVM
is installed elsewhere. The compiler is written to `build/muc` (`build\muc.exe` on Windows).

On Windows the link step dominates an incremental rebuild, so the toolchain links with
`lld` when it is available; pass `-DMUC_USE_LLD=OFF` to use the default linker instead.

The regression suites run their cases on a worker pool (`--jobs`, defaulting to the core
count), and every suite gets its own output directory, so `ctest -j` is safe and a full
run stays in the same order it would print serially.

## Use

Run `muc` from the repository root so that the default `libs` search root resolves; pass
`-I DIR` when running it elsewhere.

```sh
build/muc --version
build/muc build hello.mu -o hello
build/muc build hello.mu -o hello --run
build/muc --check hello.mu
build/muc --dump-llvm hello.mu
```

A minimal program:

```mulan
unit hello;

use cstd.stdio;

int main() {
    // SAFETY: printf only writes to stdout; no pointers are dereferenced here.
    unsafe {
        printf(c"Hello, Mulan!\n");
    }
    return 0;
}
```

`muc build` links through a host C compiler. Without `-o`, the executable is written to
the platform default (`a.exe` on Windows, `a.out` elsewhere) in the current directory.

## Tests

- `ctest --test-dir build --output-on-failure` — the full suite (C++ unit tests, CLI
  tests, and the regression corpus).
- `build/muc_unit_tests` — the C++ unit tests only.
- `python tests/regression/run.py` — the language regression corpus; add `--filter NAME`
  to run one case and `-v` for details.

## Layout

```text
src/              compiler sources
  base/           typed IDs, arenas, interning, hashing, Result
  config/         targets, build options, CompileContext, version
  source/         source manager, spans, line tables
  diag/           diagnostic IDs and rendering
  syntax/         lexer, AST, parser
  types/          type table, sizes, conversions
  hir/            typed HIR, builder, printer, verifier
  mir/            CFG MIR, lowering, printer, verifier
  codegen/        LLVM IR and object emission
libs/             standard library units (cstd bindings, std core)
doc/              user-facing documentation and version history
tests/unit/       C++ unit tests (CTest)
tests/regression/ language regression corpus
VERSION           version and build counter
```

## Documentation

- [doc/versions.md](doc/versions.md) — build and milestone history
- [doc/README.md](doc/README.md) — documentation index
- [SECURITY.md](SECURITY.md) — how to report vulnerabilities

The language and standard-library specifications are being finalized and will be published
under `doc/` as they are completed.

## Contributing

This is a pre-1.0 project with a fast-moving `main` branch. Issues and focused pull requests
are welcome; please open an issue before starting a larger change.

## License

Mulan is licensed under the Apache License 2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).
