unit variant_array_element_assign;

// Assigning a variant with a managed payload to an array element (constant and computed index).
use cstd.stdio;
use std.option;
use std.string;

String payload() { return "0123456789abcdefghijklmnopqrstuvwxyz".repeat(4); }

int main() {
    Option<String>[2] arr = [None, None];
    arr[0] = Some(payload());
    Option<String> a = Some(payload());
    arr[1] = a;
    arr[0] = None;
    int i = 1;
    arr[i] = a;
    int ok = 0;
    if arr[0].is_none() { ok += 1; }
    if arr[1].is_some() { ok += 1; }
    if a.is_some() { ok += 1; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"ok=%d\n", ok); }
    return 0;
}
