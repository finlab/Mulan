unit std_parse;

use cstd.stdio;
use std.parse;

int check_int(String text, long expected) {
    match parse_int(text) {
        Ok(value): {
            if value != expected { return 1; }
        }
        Err(_): { return 2; }
    }
    return 0;
}

int check_float(String text, double expected) {
    match parse_float(text) {
        Ok(value): {
            if value != expected { return 1; }
        }
        Err(_): { return 2; }
    }
    return 0;
}

int check_int_syntax(String text, isize expected_offset) {
    match parse_int(text) {
        Ok(_): { return 1; }
        Err(e): {
            match e {
                ParseError.Syntax(offset): {
                    if offset != expected_offset { return 2; }
                }
                ParseError.Range(_): { return 3; }
            }
        }
    }
    return 0;
}

int check_int_range(String text, isize expected_offset) {
    match parse_int(text) {
        Ok(_): { return 1; }
        Err(e): {
            match e {
                ParseError.Range(offset): {
                    if offset != expected_offset { return 2; }
                }
                ParseError.Syntax(_): { return 3; }
            }
        }
    }
    return 0;
}

int check_float_error(String text, isize expected_offset) {
    match parse_float(text) {
        Ok(_): { return 1; }
        Err(e): {
            match e {
                ParseError.Syntax(offset): {
                    if offset != expected_offset { return 2; }
                }
                ParseError.Range(_): { return 3; }
            }
        }
    }
    return 0;
}

int check_bool(String text, bool expected) {
    match parse_bool(text) {
        Ok(value): {
            if value != expected { return 1; }
        }
        Err(_): { return 2; }
    }
    return 0;
}

int main() {
    if check_int("0", 0) != 0 { return 1; }
    if check_int("-0", 0) != 0 { return 2; }
    if check_int("42", 42) != 0 { return 3; }
    if check_int("+7", 7) != 0 { return 4; }
    if check_int("-123", -123) != 0 { return 5; }
    if check_int("007", 7) != 0 { return 6; }
    if check_int("9223372036854775807", 9223372036854775807) != 0 { return 7; }
    if check_int("-9223372036854775808", -9223372036854775807 - 1) != 0 { return 8; }

    if check_int_syntax("", 0) != 0 { return 10; }
    if check_int_syntax("+", 1) != 0 { return 11; }
    if check_int_syntax("-", 1) != 0 { return 12; }
    if check_int_syntax("12a", 2) != 0 { return 13; }
    if check_int_syntax(" 12", 0) != 0 { return 14; }
    if check_int_syntax("12 ", 2) != 0 { return 15; }
    if check_int_syntax("0x10", 1) != 0 { return 16; }
    if check_int_syntax("1_000", 1) != 0 { return 17; }
    if check_int_range("9223372036854775808", 0) != 0 { return 18; }
    if check_int_range("-9223372036854775809", 1) != 0 { return 19; }
    if check_int_range("+9223372036854775808", 1) != 0 { return 20; }

    if check_float("1.5", 1.5) != 0 { return 30; }
    if check_float("-0.5", -0.5) != 0 { return 31; }
    if check_float(".5", 0.5) != 0 { return 32; }
    if check_float("1.", 1.0) != 0 { return 33; }
    if check_float("1e3", 1000.0) != 0 { return 34; }
    if check_float("1.5e-2", 0.015) != 0 { return 35; }
    if check_float("1E+2", 100.0) != 0 { return 36; }
    if check_float("0.1", 0.1) != 0 { return 37; }
    if check_float("1e-400", 0.0) != 0 { return 38; }
    if check_float_error("", 0) != 0 { return 40; }
    if check_float_error(".", 0) != 0 { return 41; }
    if check_float_error("+", 1) != 0 { return 42; }
    if check_float_error("1e", 1) != 0 { return 43; }
    if check_float_error("1e+", 1) != 0 { return 44; }
    if check_float_error(" 1.0", 0) != 0 { return 45; }
    if check_float_error("1.0 ", 3) != 0 { return 46; }
    if check_float_error("inf", 0) != 0 { return 47; }
    if check_float_error("nan", 0) != 0 { return 48; }
    if check_float_error("0x1p2", 1) != 0 { return 49; }
    if check_float_error("1_0.0", 1) != 0 { return 50; }
    if check_float_error("1.2.3", 3) != 0 { return 51; }
    match parse_float("1e309") {
        Ok(_): { return 52; }
        Err(e): {
            match e {
                ParseError.Range(offset): {
                    if offset != 0 { return 53; }
                }
                ParseError.Syntax(_): { return 54; }
            }
        }
    }
    match parse_float("-1e309") {
        Ok(_): { return 55; }
        Err(e): {
            match e {
                ParseError.Range(offset): {
                    if offset != 1 { return 56; }
                }
                ParseError.Syntax(_): { return 57; }
            }
        }
    }

    if check_bool("true", true) != 0 { return 60; }
    if check_bool("false", false) != 0 { return 61; }
    if check_bool("True", true) == 0 { return 62; }
    if check_bool("TRUE", true) == 0 { return 63; }
    if check_bool(" true", true) == 0 { return 64; }
    if check_bool("", false) == 0 { return 65; }
    if check_bool("1", true) == 0 { return 66; }

    match parse_int("12a") {
        Ok(_): { return 70; }
        Err(e): {
            if e.to_string() != "parse syntax error at byte offset 2" { return 71; }
            const String text = e.describe();
            if text != "parse syntax error at byte offset 2" { return 72; }
        }
    }
    match parse_int("9223372036854775808") {
        Ok(_): { return 73; }
        Err(e): {
            if e.to_string() != "parse range error at byte offset 0" { return 74; }
        }
    }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"std parse ok"); }
    return 0;
}
