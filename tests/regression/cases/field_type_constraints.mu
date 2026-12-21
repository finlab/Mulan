unit field_type_constraints;

use cstd.stdio;
use std.string;
use std.vector;

// Lifecycle constraints (movable/copyable) must be evaluated the same way in field
// types and declaration heads as in locals, parameters, and return types.
struct MovBox<T> where T: movable(T) { T v; }
struct CopyBox<T> where T: copyable(T) { T v; }

struct W1 { Vector<String> v; }
struct W2 { Vector<Option<String>> v; }
class C1 { public Vector<Option<String>> v; }
struct H1 { MovBox<String> b; }
struct H2 { CopyBox<String> b; }

void take_box(MovBox<String> b) { }
MovBox<String> make_box() { return MovBox<String>(v = "x"); }

int main() {
    MovBox<String> local = MovBox<String>(v = "y");
    take_box(move local);
    MovBox<String> made = make_box();
    // SAFETY: probe driver prints through C stdio.
    unsafe { printf(c"ok=%s\n", made.v.cstr()); }
    return 0;
}
