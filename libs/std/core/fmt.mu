// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.core.fmt — compiler-facing formatting contract (prelude).
//
// A type opts into f-string / std.fmt formatting by declaring conformance and providing
// a public member method:
//   String to_string() const;
// Builtin scalar/enum/String types satisfy this interface intrinsically in the compiler.

public interface IFormattable {
    String to_string() const;
}
