unit managed_temp_init;

use cstd.stdio;
use std.string;

String make_long() {
    byte[] raw = new byte[26];
    for i in 0..26 {
        raw[i] = (65 + i) as byte;
    }
    return String.from_bytes(raw).unwrap();
}

struct Holder {
    public String text;
    public int tag;
}

int main() {
    String a = make_long();
    if a != "ABCDEFGHIJKLMNOPQRSTUVWXYZ" { return 1; }

    // Aggregate field initialized from a returned temporary String.
    Holder h = { make_long(), 7 };
    if h.text != a or h.tag != 7 { return 2; }

    // Dynamic array literal elements initialized from temporary Strings.
    String[] parts = [make_long(), make_long()];
    if parts.length() != 2 or parts[0] != a or parts[1] != a { return 3; }

    // Result payload constructed from a call result, moved out via unwrap and match.
    Result<String, int> ok_made = Ok(make_long());
    String from_unwrap = (move ok_made).unwrap();
    if from_unwrap != a { return 4; }

    Result<String, int> ok_match = Ok(make_long());
    String from_match = "";
    match move ok_match {
        Ok(v): { from_match = move v; }
        Err(_): { return 5; }
    }
    if from_match != a { return 6; }

    // Copy binding out of a Result payload, released at arm end.
    Result<String, int> ok_copy = Ok(make_long());
    String from_copy = "";
    match ok_copy {
        Ok(v): { from_copy = v; }
        Err(_): { return 7; }
    }
    if from_copy != a { return 8; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"managed temp init ok"); }
    return 0;
}
