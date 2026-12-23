unit fstring_codepoint_width;

// f-string width counts Unicode code points for String and IFormattable values, so
// multi-byte text aligns by character rather than by UTF-8 byte.
use cstd.stdio;
use std.string;

class Accent : IFormattable {
    public String to_string() const { return "\u{E9}"; }
}

int main() {
    String s = "\u{4E2D}";
    String a = f"{s:>6}";
    String b = f"{s:<4}|";
    Accent accent = new Accent();
    String c = f"{accent:>3}";
    int ok = 0;
    if a.codepoint_count() == 6 and a.length() == 8 { ok += 1; }
    if b.codepoint_count() == 5 { ok += 1; }
    if c.codepoint_count() == 3 and c.length() == 4 { ok += 1; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"ok=%d\n", ok); }
    return 0;
}
