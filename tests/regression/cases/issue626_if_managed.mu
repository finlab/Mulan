unit issue626_if_managed;

use cstd.stdio;
use std.string;

class C { int v; public C(int x) { v = x; } }
interface I { int f() const; }
class D : I { int v; public D(int x) { v = x; } public int f() const { return v; } }

int main() {
    bool c = true;
    // 1. auto class + null.
    C ca = if c { new C(1) } else { null };
    // 2. auto interface via class.
    auto b = if c { new D(2) } else { null };
    // 3. expected interface.
    I i = if c { new D(3) } else { null };
    // 4. String literals.
    auto s = if c { "a" } else { "b" };
    // 5. array literals.
    auto arr = if c { [1, 2] } else { [3, 4] };
    // 6. Option/None expected.
    Option<int> o = if c { None } else { Some(1) };
    // 8. Result/Ok Err.
    Result<int, String> r = if c { Ok(1) } else { Err("x") };
    // 9. expected long with int literals.
    long l = if c { 1 } else { 2 };
    // 10. float/int? no common? should error if uncommented.
    // 11. if branch match expr.
    int m = if c { match 1 { 1: { 10 } else: { 20 } } } else { 30 };
    int oi = if o.is_none() { 0 } else { 1 };
    int ri = if r.is_ok() { 1 } else { 0 };
    // SAFETY: stdout only.
    unsafe {
        printf(c"1=%d 4=%s 5=%d 6=%d 8=%d 9=%ld m=%d\n", ca.v, s.cstr(), arr[1], oi, ri, l, m);
        fflush(null);
    }
    return 0;
}


