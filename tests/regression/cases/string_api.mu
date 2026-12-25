unit string_api;
use std.string;

// std.string high-level API: substr/split/trim/to_ascii_lower/StringBuilder and the
// derived String comparisons.

int main() {
    String s = "  Hello World  ";
    String t = s.trim();
    if t != "Hello World" { return 1; }

    String lower = t.to_ascii_lower();
    if lower != "hello world" { return 2; }

    String sub = lower.substr(0, 5);
    if sub != "hello" { return 3; }
    if sub.length() != 5 { return 4; }
    bool rejected = false;
    try { String bad = lower.substr(-5, 100); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 5; }

    String[] parts = lower.split(" ").to_array();
    if parts.length() != 2 { return 6; }
    if parts[0] != "hello" or parts[1] != "world" { return 7; }

    String[] whole = lower.split("").to_array();
    if whole.length() != 1 or whole[0] != lower { return 8; }

    byte[] raw = [104, 105];
    String from = String.from_bytes(raw).unwrap();
    if from != "hi" { return 16; }
    if String.from_bytes(raw).unwrap() != "hi" { return 18; }
    byte[] none = [];
    String empty = String.from_bytes(none).unwrap();
    if empty != "" { return 17; }

    byte[] malformed = [105 as byte, 0xC3 as byte, 0x28 as byte];
    Result<String, Utf8Error> malformed_result = String.from_bytes(malformed);
    match malformed_result {
        Ok(_): { return 26; }
        Err(error): { if error.byte_offset != 1 { return 26; } }
    }
    String unchecked = "";
    // SAFETY: this only checks raw length; no Unicode operation consumes the invalid bytes.
    unsafe { unchecked = String.from_bytes_unchecked(malformed); }
    if unchecked.length() != 3 { return 27; }

    byte[] short_owner = new byte[1];
    bool owner_rejected = false;
    try { String invalid = String.__from_owned(short_owner, 2); }
    catch (IndexException e) { owner_rejected = true; }
    if not owner_rejected { return 19; }

    char marker = 'x';
    String huge = "";
    // SAFETY: the length is a deliberate arithmetic probe (SSO max length); no byte is read.
    unsafe { huge = String.__from_static(&marker, 0x1FFFFFFFFFFFFFFF as isize); }

    StringBuilder overflow_builder = StringBuilder.with_capacity(1);
    overflow_builder.append("a");
    rejected = false;
    try { overflow_builder.append(huge); }
    catch (OutOfMemoryException e) { rejected = true; }
    if not rejected { return 20; }

    rejected = false;
    try { String joined = "a" + huge; }
    catch (OutOfMemoryException e) { rejected = true; }
    if not rejected { return 21; }

    rejected = false;
    try { char* terminated = huge.cstr(); }
    catch (OutOfMemoryException e) { rejected = true; }
    if not rejected { return 22; }

    rejected = false;
    try { String invalid_format = String.__format_float(1.0, 'n', -1, 0, false, false); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 23; }

    rejected = false;
    try {
        String too_wide = String.__format_int(
            1, 10, false, 0x7FFFFFFF, false, false);
    } catch (OutOfMemoryException e) { rejected = true; }
    if not rejected { return 24; }

    rejected = false;
    try {
        String too_precise = String.__format_float(
            1.0, 'f', 0x7FFFFFFF, 0, false, false);
    } catch (OutOfMemoryException e) { rejected = true; }
    if not rejected { return 25; }
    StringBuilder builder = StringBuilder.with_capacity(4);
    builder.append("ab");
    builder.append_char('c');
    builder.append(sub);
    String built = builder.to_string();
    if built != "abchello" { return 9; }
    if builder.length() != 8 { return 10; }

    // Uppercase sorts before lowercase, so "Hello..." < "hello...".
    if not (t < lower) { return 11; }
    if not (lower <= lower) { return 12; }
    if not (lower > t) { return 13; }
    if not (lower >= lower) { return 14; }
    if lower < t { return 15; }

    return 0;
}