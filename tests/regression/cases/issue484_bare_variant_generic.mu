unit issue484_bare_variant_generic;

use cstd.stdio;
use std.option;

int opt_or<T>(Option<T> o, T d) {
    return (move o).unwrap_or(d) as int;
}

int main() {
    Option<int> f = Some(1);
    Option<int> g = (move f).and_then(lambda (int x) => Some(x + 1));
    int o = opt_or(Some(3), 0);
    int gv = (move g).unwrap();
    // SAFETY: the test prints through C stdio.
    unsafe { printf(c"o=%d g=%d\n", o, gv); }
    if o != 3 or gv != 2 { return 1; }
    return 0;
}
