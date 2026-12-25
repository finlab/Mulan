unit string_tools;

use cstd.stdio;
use std.string;
use std.string.ascii as ascii;
use std.string.utf8 as utf8;

int main() {
    if not ascii.is_ascii(127 as byte) or ascii.is_ascii(128 as byte) { return 1; }
    if not ascii.is_digit(48 as byte) or not ascii.is_digit(57 as byte) { return 2; }
    if ascii.is_digit(65 as byte) { return 3; }
    if not ascii.is_alpha(65 as byte) or not ascii.is_alpha(122 as byte) { return 4; }
    if ascii.is_alpha(64 as byte) { return 5; }
    if not ascii.is_alphanumeric(48 as byte) or
       not ascii.is_alphanumeric(97 as byte) or ascii.is_alphanumeric(45 as byte) {
        return 6;
    }
    if not ascii.is_hex_digit(70 as byte) or not ascii.is_hex_digit(102 as byte) {
        return 7;
    }
    if ascii.is_hex_digit(71 as byte) { return 8; }
    if not ascii.is_whitespace(32 as byte) or not ascii.is_whitespace(9 as byte) {
        return 9;
    }
    if ascii.is_whitespace(65 as byte) { return 10; }
    if not ascii.is_upper(90 as byte) or ascii.is_upper(97 as byte) { return 11; }
    if not ascii.is_lower(97 as byte) or ascii.is_lower(90 as byte) { return 12; }
    if ascii.to_lower(65 as byte) != 97 or ascii.to_upper(122 as byte) != 90 {
        return 13;
    }
    if ascii.to_lower(48 as byte) != 48 { return 14; }

    String s = "aé中";
    if not utf8.is_valid(s) { return 20; }
    if not utf8.is_char_boundary(s, 0) or not utf8.is_char_boundary(s, 1) or
       not utf8.is_char_boundary(s, 3) or not utf8.is_char_boundary(s, 6) {
        return 21;
    }
    if utf8.is_char_boundary(s, 2) or utf8.is_char_boundary(s, 4) or
       utf8.is_char_boundary(s, 5) or utf8.is_char_boundary(s, 7) or
       utf8.is_char_boundary(s, -1) {
        return 22;
    }

    Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(s, 1);
    match decoded {
        Some(value): {
            if value.codepoint != 233 or value.width != 2 { return 23; }
        }
        None: { return 24; }
    }
    Option<utf8.DecodedCodepoint> last = utf8.decode_at(s, 3);
    match last {
        Some(value): {
            if value.codepoint != 20013 or value.width != 3 { return 25; }
        }
        None: { return 26; }
    }
    if utf8.decode_at(s, 6).is_some() or utf8.decode_at(s, 2).is_some() { return 27; }

    byte[] buffer = new byte[4];
    if utf8.encode_into(buffer, 0, 0x1F600) != 4 { return 30; }
    if (buffer[0] as int) != 0xF0 or (buffer[1] as int) != 0x9F or
       (buffer[2] as int) != 0x98 or (buffer[3] as int) != 0x80 {
        return 31;
    }
    if utf8.encode_into(buffer, 0, 0x4E2D) != 3 { return 32; }
    if (buffer[0] as int) != 0xE4 or (buffer[1] as int) != 0xB8 or
       (buffer[2] as int) != 0xAD {
        return 33;
    }

    bool rejected = false;
    try { isize width = utf8.encode_into(buffer, 0, 0xD800); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 34; }
    rejected = false;
    try { isize width = utf8.encode_into(buffer, 0, 0x110000); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 35; }
    rejected = false;
    try { isize width = utf8.encode_into(new byte[1], 0, 0x4E2D); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 36; }

    byte[] malformed = [0xC3 as byte, 0x28 as byte];
    Result<String, Utf8Error> malformed_result = String.from_bytes(malformed);
    match malformed_result {
        Ok(_): { return 37; }
        Err(error): { if error.byte_offset != 0 { return 37; } }
    }
    String bad = "";
    // SAFETY: the bytes are deliberately invalid; only utf8 validation inspects this String.
    unsafe { bad = String.from_bytes_unchecked(malformed); }
    if utf8.is_valid(bad) or utf8.decode_at(bad, 0).is_some() { return 38; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"string tools ok"); }
    return 0;
}
