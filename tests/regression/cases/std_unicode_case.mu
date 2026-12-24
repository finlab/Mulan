unit std_unicode_case;

use cstd.stdio;
use std.string;
use std.unicode.case;

int check_scalar_mappings() {
    if to_lowercase(0x41) != 0x61 or to_lowercase(0x4E2D) != 0x4E2D or
       to_lowercase(0x1F600) != 0x1F600 or to_lowercase(0xD800) != 0xD800 {
        return 1;
    }
    if to_uppercase(0x61) != 0x41 or to_uppercase(0x00DF) != 0x00DF or
       to_uppercase(0x1F80) != 0x1F88 or to_uppercase(0x10FFFF) != 0x10FFFF {
        return 2;
    }
    if to_titlecase(0x01C6) != 0x01C5 or to_titlecase(0x01C5) != 0x01C5 or
       to_titlecase(0x61) != 0x41 {
        return 3;
    }
    if to_lowercase(0x130) != 0x69 or to_lowercase(0x03A3) != 0x03C3 {
        return 4;
    }
    if case_fold(0x41) != 0x61 or case_fold(0x1E9E) != 0x00DF or
       case_fold(0x1F88) != 0x1F80 or case_fold(0x03A3) != 0x03C3 or
       case_fold(0x00DF) != 0x00DF {
        return 5;
    }
    return 0;
}

int check_scalar_errors() {
    bool rejected = false;
    try { int bad = to_lowercase(-1); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 1; }
    rejected = false;
    try { int bad = to_uppercase(0x110000); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 2; }
    rejected = false;
    try { int bad = to_titlecase(-5); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 3; }
    rejected = false;
    try { int bad = case_fold(0x110000); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 4; }
    return 0;
}

int check_ascii_and_expansions() {
    if "".to_lower() != "" or "".to_upper() != "" or "".to_title() != "" or
       "".case_fold() != "" {
        return 1;
    }
    if "Hello, World!".to_lower() != "hello, world!" or
       "Hello, World!".to_upper() != "HELLO, WORLD!" or
       "Hello, World!".case_fold() != "hello, world!" {
        return 2;
    }
    if "abc".to_title() != "ABC" or "Hello, World!".to_title() != "HELLO, WORLD!" {
        return 3;
    }
    if "\u{DF}".to_upper() != "SS" or "stra\u{DF}e".to_upper() != "STRASSE" or
       "\u{FB01}".to_upper() != "FI" or "\u{01C6}".to_upper() != "\u{01C4}" {
        return 4;
    }
    if "\u{1F80}".to_upper() != "\u{1F08}\u{0399}" or
       "\u{0390}".to_upper() != "\u{0399}\u{0308}\u{0301}" {
        return 5;
    }
    if "\u{0130}".to_lower() != "i\u{307}" or "\u{130}".case_fold() != "i\u{307}" {
        return 6;
    }
    if "\u{1E9E}".case_fold() != "ss" or "Stra\u{DF}e".case_fold() != "strasse" or
       "\u{03A3}".case_fold() != "\u{03C3}" {
        return 7;
    }
    if "\u{DF}".to_title() != "Ss" or "\u{01C6}".to_title() != "\u{01C5}" or
       "\u{01C6}".to_lower() != "\u{01C6}" {
        return 8;
    }
    String long_lower = "\u{DC}BER".repeat(10).to_lower();
    if long_lower != "\u{FC}ber".repeat(10) or long_lower.length() != 50 {
        return 9;
    }
    return 0;
}

int check_final_sigma() {
    if "\u{03A3}".to_lower() != "\u{03C3}" { return 1; }
    if "\u{039F}\u{03A3}".to_lower() != "\u{03BF}\u{03C2}" { return 2; }
    if "\u{039F}\u{03A3}\u{0391}".to_lower() != "\u{03BF}\u{03C3}\u{03B1}" {
        return 3;
    }
    if "A\u{03A3}B".to_lower() != "a\u{03C3}b" { return 4; }
    if "A\u{03A3} ".to_lower() != "a\u{03C2} " { return 5; }
    if "A\u{03A3}".to_lower() != "a\u{03C2}" { return 6; }
    if "A\u{0301}\u{03A3}".to_lower() != "a\u{0301}\u{03C2}" { return 7; }
    if "A\u{03A3}\u{0301}B".to_lower() != "a\u{03C3}\u{0301}b" { return 8; }
    if "\u{02B0}\u{03A3}".to_lower() != "\u{02B0}\u{03C3}" { return 9; }
    if "\u{00AA}\u{03A3}".to_lower() != "\u{00AA}\u{03C2}" { return 10; }
    if "A'\u{03A3}".to_lower() != "a'\u{03C2}" { return 11; }
    if "A.\u{03A3}".to_lower() != "a.\u{03C2}" { return 12; }
    if "\u{039F}\u{03A3}.".to_lower() != "\u{03BF}\u{03C2}." { return 13; }
    return 0;
}

int check_malformed_utf8() {
    byte[] malformed = [0xC3 as byte, 0x28 as byte];
    String bad = "";
    // SAFETY: the test only checks that case conversion rejects malformed bytes.
    unsafe { bad = String.from_bytes_unchecked(malformed); }
    bool rejected = false;
    try { String s = bad.to_lower(); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 1; }
    rejected = false;
    try { String s = bad.to_upper(); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 2; }
    rejected = false;
    try { String s = bad.to_title(); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 3; }
    rejected = false;
    try { String s = bad.case_fold(); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 4; }
    return 0;
}

int main() {
    int code = check_scalar_mappings();
    if code != 0 { return code; }
    code = check_scalar_errors();
    if code != 0 { return code; }
    code = check_ascii_and_expansions();
    if code != 0 { return code; }
    code = check_final_sigma();
    if code != 0 { return code; }
    code = check_malformed_utf8();
    if code != 0 { return code; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"unicode case ok"); }
    return 0;
}
