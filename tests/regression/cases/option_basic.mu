unit option_basic;

use std.option;
use cstd.stdio;
use std.string;

Option<int> half(int x) {
    if x % 2 == 0 { return Some(x / 2); }
    return None;
}

int inc(int x) { return x + 1; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Option<int> a = Some(3);
        Option<int> b = None;
        int a_some = if a.is_some() { 1 } else { 0 };
        int b_some = if b.is_some() { 1 } else { 0 };
        printf(c"%d %d %d %d\n", a_some, b_some, a.unwrap_or(-1), b.unwrap_or(-1));

        // map and a match-based and_then both keep `None` as `None`.
        Option<int> mapped = a.map(inc);
        Option<int> chained = match a {
            Some(v): half(v);
            None: None;
        };
        printf(c"%d %d\n", mapped.unwrap_or(0), chained.unwrap_or(0));
        Option<int> odd = Some(5);
        Option<int> odd_chained = match odd {
            Some(v): half(v);
            None: None;
        };
        int odd_none = if odd_chained.is_none() { 1 } else { 0 };
        printf(c"%d\n", odd_none);

        // A String payload is owned by the option and released with it.
        {
            Option<String> s = Some("hello");
            match s {
                Some(v): { printf(c"string %s\n", v.cstr()); }
                None: { printf(c"string none\n"); }
            }
        }

        int k = match a {
            Some(v): v * 10;
            None: 0;
        };
        printf(c"%d\n", k);
    }
    return 0;
}
