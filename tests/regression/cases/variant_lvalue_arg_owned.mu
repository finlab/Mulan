// variant_lvalue_arg_owned.mu — by-value variant arguments and literal fields own their payload once
unit variant_lvalue_arg_owned;

use cstd.stdio;
use std.option;
use std.string;

struct Holder {
    Option<String> v;
}

String payload() { return "0123456789abcdefghijklmnopqrstuvwxyz".repeat(4); }

int some_of(Option<String> o) { return if o.is_some() { 1 } else { 0 }; }

int main() {
    Holder h = Holder(v = Some(payload()));
    int prvalue = some_of(Some(payload()));
    Option<String> a = Some(payload());
    int lvalue = some_of(a);
    Option<String>[1] arr = [Some(payload())];
    int arr_some = if arr[0].is_some() { 1 } else { 0 };
    int kept = if a.is_some() { 1 } else { 0 };
    int h_some = if h.v.is_some() { 1 } else { 0 };
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"%d %d %d %d %d\n", h_some, prvalue, lvalue, arr_some, kept); }
    return 0;
}
