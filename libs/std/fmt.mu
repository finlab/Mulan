// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.fmt — typed formatting entry points built on std.core.fmt.IFormattable.
//
// Builtin formattable types use free-function overloads here; user-defined types satisfy
// IFormattable and reach formatting through the generic overload. f-string lowering uses
// the same default formatting semantics.

// Signed integers (decimal, invariant locale).
public String to_string(char value) {
    return String.__format_int(value as long, 10, false, 0, false, false);
}

public String to_string(short value) {
    return String.__format_int(value as long, 10, false, 0, false, false);
}

public String to_string(int value) {
    return String.__format_int(value as long, 10, false, 0, false, false);
}

public String to_string(long value) {
    return String.__format_int(value, 10, false, 0, false, false);
}

public String to_string(isize value) {
    return String.__format_int(value as long, 10, false, 0, false, false);
}

// Unsigned integers (decimal, invariant locale).
public String to_string(byte value) {
    return String.__format_uint(value as ulong, 10, false, 0, false, false);
}

public String to_string(ushort value) {
    return String.__format_uint(value as ulong, 10, false, 0, false, false);
}

public String to_string(uint value) {
    return String.__format_uint(value as ulong, 10, false, 0, false, false);
}

public String to_string(ulong value) {
    return String.__format_uint(value, 10, false, 0, false, false);
}

public String to_string(usize value) {
    return String.__format_uint(value as ulong, 10, false, 0, false, false);
}

public String to_string(bool value) {
    if value { return "true"; }
    return "false";
}

public String to_string(float value) {
    return String.__format_float32(value as double, 'g', -1, 0, false, false);
}

public String to_string(double value) {
    return String.__format_float(value, 'g', -1, 0, false, false);
}

public String to_string(String value) {
    return move value;
}

// User-defined/enum/library values implementing IFormattable. Passing by value lets enum
// constants and temporary values use the same spelling; use the direct member method
// `value.to_string()` / f-string when a non-copyable lvalue must not be copied.
public String to_string<T>(T value) where T: IFormattable {
    return value.to_string();
}
