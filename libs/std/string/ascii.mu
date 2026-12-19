// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.string.ascii — table-free ASCII byte predicates and transforms.

public bool is_ascii(byte value) {
    return value <= 0x7F;
}

public bool is_digit(byte value) {
    return value >= 48 and value <= 57;
}

public bool is_alpha(byte value) {
    return (value >= 65 and value <= 90) or (value >= 97 and value <= 122);
}

public bool is_alphanumeric(byte value) {
    return is_digit(value) or is_alpha(value);
}

public bool is_hex_digit(byte value) {
    return is_digit(value) or (value >= 65 and value <= 70) or
           (value >= 97 and value <= 102);
}

public bool is_whitespace(byte value) {
    return value == 32 or value == 9 or value == 10 or value == 13 or value == 11 or
           value == 12;
}

public bool is_upper(byte value) {
    return value >= 65 and value <= 90;
}

public bool is_lower(byte value) {
    return value >= 97 and value <= 122;
}

public byte to_lower(byte value) {
    const int raw = value as int;
    if raw >= 65 and raw <= 90 { return (raw + 32) as byte; }
    return value;
}

public byte to_upper(byte value) {
    const int raw = value as int;
    if raw >= 97 and raw <= 122 { return (raw - 32) as byte; }
    return value;
}
