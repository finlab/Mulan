unit const_match_value_write;
use std.option;
class C { public int v; C(int x) { v = x; } }
int main() {
    const Option<C> o = Some(new C(1));
    match o {
        Some(c): { c.v = 9; }
        None: { }
    }
    return 0;
}
