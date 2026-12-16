unit const_unwrap_copy;
use std.option;
class C { public int v; C(int x) { v = x; } }
int main() {
    const Option<C> o = Some(new C(1));
    C c = o.unwrap();
    c.v = 9;
    return 0;
}
