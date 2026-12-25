unit std_unicode_convert;

use cstd.stdio;
use std.unicode.convert;

bool same_bytes(const byte[] a, const byte[] b) {
    if a.length() != b.length() { return false; }
    for i in 0..a.length() {
        if a[i] != b[i] { return false; }
    }
    return true;
}

bool same_units(const ushort[] a, const ushort[] b) {
    if a.length() != b.length() { return false; }
    for i in 0..a.length() {
        if a[i] != b[i] { return false; }
    }
    return true;
}

bool same_points(const int[] a, const int[] b) {
    if a.length() != b.length() { return false; }
    for i in 0..a.length() {
        if a[i] != b[i] { return false; }
    }
    return true;
}

int check_empty_and_ascii() {
    ushort[] no_units = [];
    int[] no_points = [];
    byte[] no_bytes = [];
    if "".to_utf16().length() != 0 or "".to_utf32().length() != 0 or
       "".to_utf16_le().length() != 0 or "".to_utf16_be().length() != 0 or
       "".to_utf32_le().length() != 0 or "".to_utf32_be().length() != 0 {
        return 1;
    }
    if from_utf16(no_units).unwrap() != "" or from_utf32(no_points).unwrap() != "" or
       from_utf16_le(no_bytes).unwrap() != "" or from_utf16_be(no_bytes).unwrap() != "" or
       from_utf32_le(no_bytes).unwrap() != "" or from_utf32_be(no_bytes).unwrap() != "" {
        return 2;
    }
    if not is_valid_utf16(no_units) or not is_valid_utf32(no_points) or
       not is_valid_utf16_le(no_bytes) or not is_valid_utf16_be(no_bytes) or
       not is_valid_utf32_le(no_bytes) or not is_valid_utf32_be(no_bytes) {
        return 3;
    }

    ushort[] ascii_units = [0x61, 0x62, 0x63];
    if not same_units("abc".to_utf16(), ascii_units) { return 4; }
    if not same_points("abc".to_utf32(), [0x61, 0x62, 0x63]) { return 5; }
    if from_utf16(ascii_units).unwrap() != "abc" { return 6; }
    if not same_bytes("abc".to_utf16_le(), [0x61, 0x00, 0x62, 0x00, 0x63, 0x00]) {
        return 7;
    }
    if not same_bytes("abc".to_utf16_be(), [0x00, 0x61, 0x00, 0x62, 0x00, 0x63]) {
        return 8;
    }
    if not same_bytes("abc".to_utf32_le(),
                      [0x61, 0, 0, 0, 0x62, 0, 0, 0, 0x63, 0, 0, 0]) {
        return 9;
    }
    if not same_bytes("abc".to_utf32_be(),
                      [0, 0, 0, 0x61, 0, 0, 0, 0x62, 0, 0, 0, 0x63]) {
        return 10;
    }
    return 0;
}

int check_mixed_and_orders() {
    // Mixed widths: A + U+00E9 + U+4E2D + U+1F600.
    String mixed = "A\u{E9}\u{4E2D}\u{1F600}";
    ushort[] mixed_units = [0x0041, 0x00E9, 0x4E2D, 0xD83D, 0xDE00];
    if not same_units(mixed.to_utf16(), mixed_units) { return 11; }
    if not same_points(mixed.to_utf32(), [0x41, 0xE9, 0x4E2D, 0x1F600]) { return 12; }
    if from_utf16(mixed_units).unwrap() != mixed { return 13; }
    if from_utf32(mixed.to_utf32()).unwrap() != mixed { return 14; }

    byte[] mixed_utf16_le = [
        0x41, 0x00, 0xE9, 0x00, 0x2D, 0x4E, 0x3D, 0xD8, 0x00, 0xDE];
    byte[] mixed_utf16_be = [
        0x00, 0x41, 0x00, 0xE9, 0x4E, 0x2D, 0xD8, 0x3D, 0xDE, 0x00];
    byte[] mixed_utf32_le = [
        0x41, 0, 0, 0, 0xE9, 0, 0, 0, 0x2D, 0x4E, 0, 0, 0x00, 0xF6, 0x01, 0x00];
    byte[] mixed_utf32_be = [
        0, 0, 0, 0x41, 0, 0, 0, 0xE9, 0, 0, 0x4E, 0x2D, 0, 0x01, 0xF6, 0x00];
    if not same_bytes(mixed.to_utf16_le(), mixed_utf16_le) { return 15; }
    if not same_bytes(mixed.to_utf16_be(), mixed_utf16_be) { return 16; }
    if not same_bytes(mixed.to_utf32_le(), mixed_utf32_le) { return 17; }
    if not same_bytes(mixed.to_utf32_be(), mixed_utf32_be) { return 18; }
    if from_utf16_le(mixed_utf16_le).unwrap() != mixed { return 19; }
    if from_utf16_be(mixed_utf16_be).unwrap() != mixed { return 20; }
    if from_utf32_le(mixed_utf32_le).unwrap() != mixed { return 21; }
    if from_utf32_be(mixed_utf32_be).unwrap() != mixed { return 22; }
    return 0;
}

int check_bounds_and_bom() {
    // Scalar boundaries: 1/2/3/4-byte UTF-8 and the UTF-16 surrogate range edges.
    String bounds = "\u{0}\u{7F}\u{80}\u{7FF}\u{800}\u{D7FF}\u{E000}\u{FFFF}\u{10000}\u{10FFFF}";
    if from_utf16(bounds.to_utf16()).unwrap() != bounds { return 23; }
    if from_utf32(bounds.to_utf32()).unwrap() != bounds { return 24; }
    if from_utf16_le(bounds.to_utf16_le()).unwrap() != bounds { return 25; }
    if from_utf16_be(bounds.to_utf16_be()).unwrap() != bounds { return 26; }
    if from_utf32_le(bounds.to_utf32_le()).unwrap() != bounds { return 27; }
    if from_utf32_be(bounds.to_utf32_be()).unwrap() != bounds { return 28; }
    if not same_units("\u{10FFFF}".to_utf16(), [0xDBFF, 0xDFFF]) { return 29; }
    if not same_points("\u{10000}".to_utf32(), [0x10000]) { return 30; }

    // A leading U+FEFF stays data (no BOM insertion or stripping).
    String bom = "\u{FEFF}x";
    if not same_units(bom.to_utf16(), [0xFEFF, 0x78]) { return 31; }
    if not same_points(bom.to_utf32(), [0xFEFF, 0x78]) { return 32; }
    if from_utf16(bom.to_utf16()).unwrap() != bom { return 33; }
    if from_utf16_le(bom.to_utf16_le()).unwrap() != bom { return 34; }
    return 0;
}

int check_utf16_errors() {
    // Ill-formed UTF-16 units.
    ushort[] lone_high = [0xD800];
    ushort[] high_then_ascii = [0x0041, 0xD800, 0x0041];
    ushort[] lone_low = [0xDC00];
    ushort[] two_high = [0xD800, 0xD800];
    ushort[] reversed_pair = [0xDE00, 0xD83D];
    ushort[] pair_prefix = [0xD83D, 0xDE00, 0xDC00];
    if is_valid_utf16(lone_high) or is_valid_utf16(high_then_ascii) or
       is_valid_utf16(lone_low) or is_valid_utf16(two_high) or
       is_valid_utf16(reversed_pair) or is_valid_utf16(pair_prefix) {
        return 35;
    }
    Result<String, Utf16Error> r16 = from_utf16(lone_high);
    match r16 {
        Ok(_): { return 36; }
        Err(e): { if e.unit_index != 0 { return 37; } }
    }
    r16 = from_utf16(high_then_ascii);
    match r16 {
        Ok(_): { return 38; }
        Err(e): { if e.unit_index != 1 { return 39; } }
    }
    r16 = from_utf16(two_high);
    match r16 {
        Ok(_): { return 40; }
        Err(e): { if e.unit_index != 0 { return 41; } }
    }
    r16 = from_utf16(reversed_pair);
    match r16 {
        Ok(_): { return 42; }
        Err(e): { if e.unit_index != 0 { return 43; } }
    }
    r16 = from_utf16(pair_prefix);
    match r16 {
        Ok(_): { return 44; }
        Err(e): { if e.unit_index != 2 { return 45; } }
    }
    return 0;
}

int check_utf16_byte_errors() {
    // Ill-formed UTF-16 bytes: truncation and byte order.
    byte[] odd_one = [0x41];
    byte[] odd_three = [0x41, 0x00, 0x42];
    byte[] bad_le = [0x00, 0xD8];
    byte[] bad_be = [0xD8, 0x00];
    if is_valid_utf16_le(odd_one) or is_valid_utf16_le(odd_three) or
       is_valid_utf16_be(odd_three) or is_valid_utf16_le(bad_le) or
       is_valid_utf16_be(bad_be) {
        return 46;
    }
    byte[] mixed_utf16_le = [0x41, 0x00, 0xE9, 0x00, 0x2D, 0x4E, 0x3D, 0xD8, 0x00, 0xDE];
    byte[] mixed_utf16_be = [0x00, 0x41, 0x00, 0xE9, 0x4E, 0x2D, 0xD8, 0x3D, 0xDE, 0x00];
    if not is_valid_utf16_le(mixed_utf16_le) or not is_valid_utf16_be(mixed_utf16_be) {
        return 47;
    }
    Result<String, Utf16Error> r16 = from_utf16_le(odd_one);
    match r16 {
        Ok(_): { return 48; }
        Err(e): { if e.unit_index != 0 { return 49; } }
    }
    r16 = from_utf16_be(odd_three);
    match r16 {
        Ok(_): { return 50; }
        Err(e): { if e.unit_index != 1 { return 51; } }
    }
    r16 = from_utf16_le(bad_le);
    match r16 {
        Ok(_): { return 52; }
        Err(e): { if e.unit_index != 0 { return 53; } }
    }
    r16 = from_utf16_be(bad_be);
    match r16 {
        Ok(_): { return 54; }
        Err(e): { if e.unit_index != 0 { return 55; } }
    }
    return 0;
}

int check_utf32_errors() {
    // Ill-formed UTF-32 scalars.
    int[] negative_point = [-1];
    int[] big_point = [0x41, 0x110000];
    int[] surrogate_point = [0xD800];
    int[] trailing_surrogate = [0x41, 0x42, 0xDFFF];
    if is_valid_utf32(negative_point) or is_valid_utf32(big_point) or
       is_valid_utf32(surrogate_point) or is_valid_utf32(trailing_surrogate) {
        return 56;
    }
    if not is_valid_utf32("A\u{E9}\u{4E2D}\u{1F600}".to_utf32()) { return 57; }
    Result<String, Utf32Error> r32 = from_utf32(negative_point);
    match r32 {
        Ok(_): { return 58; }
        Err(e): { if e.unit_index != 0 { return 59; } }
    }
    r32 = from_utf32(big_point);
    match r32 {
        Ok(_): { return 60; }
        Err(e): { if e.unit_index != 1 { return 61; } }
    }
    r32 = from_utf32(trailing_surrogate);
    match r32 {
        Ok(_): { return 62; }
        Err(e): { if e.unit_index != 2 { return 63; } }
    }
    return 0;
}

int check_utf32_byte_errors() {
    // Ill-formed UTF-32 bytes: truncation, byte order, and high-bit patterns.
    byte[] short32 = [0x41, 0, 0, 0, 0];
    byte[] big_le_bytes = [0x00, 0x00, 0x00, 0x11];
    byte[] all_ones = [0xFF, 0xFF, 0xFF, 0xFF];
    byte[] surrogate_le_bytes = [0x00, 0xD8, 0x00, 0x00];
    byte[] negative_be_bytes = [0x80, 0x00, 0x00, 0x00];
    if is_valid_utf32_le(short32) or is_valid_utf32_be(short32) or
       is_valid_utf32_le(big_le_bytes) or not is_valid_utf32_be(big_le_bytes) or
       is_valid_utf32_le(all_ones) or is_valid_utf32_be(all_ones) or
       is_valid_utf32_le(surrogate_le_bytes) or is_valid_utf32_be(negative_be_bytes) {
        return 64;
    }
    byte[] mixed_utf32_le = [
        0x41, 0, 0, 0, 0xE9, 0, 0, 0, 0x2D, 0x4E, 0, 0, 0x00, 0xF6, 0x01, 0x00];
    byte[] mixed_utf32_be = [
        0, 0, 0, 0x41, 0, 0, 0, 0xE9, 0, 0, 0x4E, 0x2D, 0, 0x01, 0xF6, 0x00];
    if not is_valid_utf32_le(mixed_utf32_le) or not is_valid_utf32_be(mixed_utf32_be) {
        return 65;
    }
    if from_utf32_be(big_le_bytes).unwrap() != "\u{11}" { return 66; }
    Result<String, Utf32Error> r32 = from_utf32_le(short32);
    match r32 {
        Ok(_): { return 67; }
        Err(e): { if e.unit_index != 1 { return 68; } }
    }
    r32 = from_utf32_le(big_le_bytes);
    match r32 {
        Ok(_): { return 69; }
        Err(e): { if e.unit_index != 0 { return 70; } }
    }
    r32 = from_utf32_le(all_ones);
    match r32 {
        Ok(_): { return 71; }
        Err(e): { if e.unit_index != 0 { return 72; } }
    }
    r32 = from_utf32_le(surrogate_le_bytes);
    match r32 {
        Ok(_): { return 73; }
        Err(e): { if e.unit_index != 0 { return 74; } }
    }
    r32 = from_utf32_be(negative_be_bytes);
    match r32 {
        Ok(_): { return 75; }
        Err(e): { if e.unit_index != 0 { return 76; } }
    }
    return 0;
}

int check_malformed_utf8() {
    // Malformed UTF-8 in a String (built unchecked) throws IndexException.
    byte[] malformed = [0xC3 as byte, 0x28 as byte];
    String bad = "";
    // SAFETY: the test only checks that conversion rejects the malformed bytes.
    unsafe { bad = String.from_bytes_unchecked(malformed); }
    bool rejected = false;
    try { ushort[] bad_units = bad.to_utf16(); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 77; }
    rejected = false;
    try { int[] bad_points = bad.to_utf32(); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 78; }
    rejected = false;
    try { byte[] bad_le_units = bad.to_utf16_le(); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 79; }
    rejected = false;
    try { byte[] bad_be_points = bad.to_utf32_be(); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 80; }
    return 0;
}

int main() {
    int code = check_empty_and_ascii();
    if code != 0 { return code; }
    code = check_mixed_and_orders();
    if code != 0 { return code; }
    code = check_bounds_and_bom();
    if code != 0 { return code; }
    code = check_utf16_errors();
    if code != 0 { return code; }
    code = check_utf16_byte_errors();
    if code != 0 { return code; }
    code = check_utf32_errors();
    if code != 0 { return code; }
    code = check_utf32_byte_errors();
    if code != 0 { return code; }
    code = check_malformed_utf8();
    if code != 0 { return code; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"unicode convert ok"); }
    return 0;
}
