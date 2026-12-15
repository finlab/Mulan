unit zst_align;

use cstd.stdio;
use std.mem;

align(16) struct Empty16 { }
align(8) struct Empty8 { }
align(16) packed struct PackedEmpty16 { }
align(8) union U { Empty8 e; }
struct Holder { byte b; Empty16 e; int x; }
type Empty16Arr = Empty16[12];

int main() {
    if sizeof(Empty16) != 0 or alignof(Empty16) != 16 { return 1; }
    if sizeof(PackedEmpty16) != 0 or alignof(PackedEmpty16) != 16 { return 2; }
    if sizeof(U) != 0 or alignof(U) != 8 { return 3; }
    if sizeof(Holder) != 32 or offsetof(Holder, e) != 16 or offsetof(Holder, x) != 16 { return 4; }
    Empty16[4] arr = [];
    if sizeof(Empty16Arr) != 0 or alignof(Empty16Arr) != 16 { return 5; }
    Empty16* p = null;
    // SAFETY: alloc_object returns a non-null aligned canonical pointer for ZSTs.
    unsafe { p = alloc_object<Empty16>(); }
    if p == null or (p as usize) % 16 != 0 { return 6; }
    // SAFETY: freeing a ZST object is a no-op for a pointer from alloc_object.
    unsafe { free_object<Empty16>(p); }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"zst align ok"); }
    return 0;
}
