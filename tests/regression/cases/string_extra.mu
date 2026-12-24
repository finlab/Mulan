unit string_extra;

use cstd.stdio;
use std.string;

int main() {
    if "ab".center_pad(5) != " ab  " or "ab".center_pad(6) != "  ab  " or
       "ab".center_pad(4, '0') != "0ab0" or "ab".center_pad(1) != "ab" {
        return 1;
    }
    bool rejected = false;
    try { String bad = "a".center_pad(-1); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 2; }
    rejected = false;
    try { String bad = "a".center_pad(3, '\xFF'); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 3; }

    if "é".codepoint_center_pad(4) != " é  " or
       "é".codepoint_center_pad(4, 0x4E2D) != "中é中中" or
       "a".codepoint_center_pad(3, 0x4E2D) != "中a中" or
       "aé中".codepoint_center_pad(2) != "aé中" {
        return 4;
    }
    rejected = false;
    try { String bad = "a".codepoint_center_pad(2, 0xD800); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 5; }
    rejected = false;
    try { String bad = "a".codepoint_center_pad(1, 0xD800); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 18; }

    byte[] bytes = "aé".to_bytes();
    if bytes.length() != 3 or (bytes[0] as int) != 97 or
       (bytes[1] as int) != 195 or (bytes[2] as int) != 169 {
        return 6;
    }
    if "".to_bytes().length() != 0 { return 7; }

    if not "".is_blank() or not " \t\r\n".is_blank() or not "\u{000B}\u{000C}".is_blank() {
        return 8;
    }
    if " a ".is_blank() or "a".is_blank() or "\u{3000}".is_blank() { return 9; }

    match "hello".strip_prefix("he") {
        Some(rest): { if rest != "llo" { return 10; } }
        None: { return 11; }
    }
    if "hello".strip_prefix("lo").is_some() { return 12; }
    if "é中".strip_prefix("é").unwrap() != "中" { return 13; }
    match "hello".strip_suffix("lo") {
        Some(rest): { if rest != "hel" { return 14; } }
        None: { return 15; }
    }
    if "hello".strip_suffix("he").is_some() { return 16; }
    if "é中".strip_suffix("中").unwrap() != "é" { return 17; }

    StringBuilder builder = StringBuilder.with_capacity(4);
    if builder.capacity() != 4 { return 20; }
    builder.append("ab");
    builder.reserve(10);
    if builder.capacity() < 12 { return 21; }
    builder.append("cd");
    if builder.length() != 4 { return 22; }
    builder.truncate(3);
    if builder.length() != 3 or builder.to_string() != "abc" { return 23; }
    builder.truncate(100);
    if builder.length() != 3 { return 24; }
    rejected = false;
    try { builder.truncate(-1); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 25; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"string extra ok"); }
    return 0;
}
