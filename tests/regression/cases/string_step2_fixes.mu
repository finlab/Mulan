unit string_step2_fixes;
use std.mem;
use std.string;
use cstd.stdio;

struct Holder { int[] xs; }

int main() {
    String empty_lower = "".to_ascii_lower();
    if empty_lower.length() != 0 { return 1; }

    Holder h = {};
    fill<int>(h.xs, 7);
    copy<int>(h.xs, h.xs);

    StringBuilder zero = StringBuilder.with_capacity(0);
    zero.append("x");
    if zero.to_string() != "x" { return 2; }

    StringBuilder a = StringBuilder.with_capacity(16);
    a.append("abc");
    StringBuilder b = a;
    b.append("XYZ");
    a.append("def");
    if b.to_string() != "abcXYZ" { return 3; }
    if a.to_string() != "abcdef" { return 4; }

    String none = repeat("", 100000000);
    if none.length() != 0 { return 5; }
    bool oom = false;
    try { String bad = repeat("ab", 0x7FFFFFFFFFFFFFFF as isize); }
    catch (OutOfMemoryError e) { oom = true; }
    if not oom { return 6; }

    String ab = "ab";
    String formatted = f"[{1:<08}][{1.5:08.2f}][{true:>6}][{ab:>4}][{ab:*^6}]";
    if formatted != "[10000000][00001.50][  true][  ab][**ab**]" { return 7; }
    String big = f"{1e300}";
    if big.length() != 308 { return 8; }
    String frac = f"{1.5:.100f}";
    if frac.length() != 102 { return 9; }

    // SAFETY: test writes fixed text through C stdio.
    unsafe { puts(c"step2 ok"); }
    return 0;
}
