int main() {
    // Decimal formatting must use the unsigned conversion: the value is above
    // INT64_MAX and would otherwise print as a negative number.
    ulong value = 18446744073709551615UL;
    if f"{value}" != "18446744073709551615" { return 1; }

    // Hex and octal are bit-preserving and share the signed helper.
    if f"{value:x}" != "ffffffffffffffff" { return 2; }
    if f"{value:X}" != "FFFFFFFFFFFFFFFF" { return 3; }

    // Zero padding still applies to the unsigned decimal path.
    if f"{5u:05}" != "00005" { return 4; }

    // Signed formatting keeps its sign and padding.
    long negative = -255L;
    if f"{negative}" != "-255" { return 5; }
    if f"{negative:06}" != "-00255" { return 6; }
    return 0;
}
