// vector_borrow_layers — layout-mutable Vector guards block only structural mutation.
// Element reads/writes are shallow aliases: items() allows v[0] read/write; `for const ref`
// allows alias element writes and observes them; structural edits throw BorrowConflictException.
unit vector_borrow_layers;

use cstd.stdio;
use std.vector;

void raise_inside(Vector<int> v) {
    for const ref x in v {
        throw IndexException();
    }
}

int return_from_loop(ref Vector<int> v) {
    for ref x in v {
        x += 5;
        return x;
    }
    return -1;
}

int main() {
    Vector<int> v = [1, 2, 3];
    int const_loop = 0;
    for const ref x in v {
        int got = 0;
        try { v.push_back(9); } catch (BorrowConflictException e) { got += 1; }
        try { auto m = v.items_mut(); } catch (BorrowConflictException e) { got += 1; }
        try { auto r = v.items(); } catch (BorrowConflictException e) { got += 2; }
        Option<int> hit = v.find(lambda (const ref int z) => z > 0);
        if hit.is_some() { got += 4; }
        v[0] = 40;
        if x == 1 or x == 40 { got += 8; }
        const_loop += got;
        break;
    }
    int ref_loop = 0;
    for ref x in v {
        int got = 0;
        try { v.push_back(9); } catch (BorrowConflictException e) { got += 1; }
        try { auto r = v.items(); } catch (BorrowConflictException e) { got += 1; }
        try { auto m = v.items_mut(); } catch (BorrowConflictException e) { got += 1; }
        Option<int> hit = v.find(lambda (const ref int z) => z > 0);
        if hit.is_some() { got += 4; }
        ref_loop += got;
        x += 1;
        break;
    }
    int cursor = 0;
    {
        auto it = v.items();
        int before = v[0];
        v[0] = 42;
        try { v.push_back(9); } catch (BorrowConflictException e) { cursor += 1; }
        if before == 42 or v[0] != 42 { return 7; }
    }
    int binding = 0;
    {
        Vector<int> alias = v;
        ref int r = v[0];
        try { alias.push_back(9); } catch (BorrowConflictException e) { binding += 1; }
        r += 1;
    }
    int const_binding = 0;
    {
        Vector<int> alias2 = v;
        const ref int c = v[0];
        try { alias2.pop_back(); } catch (BorrowConflictException e) { const_binding += 1; }
    }
    int caught = 0;
    try { raise_inside(v); } catch (IndexException e) { caught = 1; }
    int ret = return_from_loop(v);
    int moved = 0;
    Vector<int> mv = [1, 2, 3];
    for move x in mv {
        moved += x;
    }
    int guarded = 0;
    try { v.push_back(4); } catch (BorrowConflictException e) { guarded = 1; }
    // SAFETY: probe driver prints through C stdio.
    unsafe {
        printf(c"const=%d ref=%d cursor=%d binding=%d guarded=%d v0=%d len=%ld\n",
               const_loop, ref_loop, cursor, binding, guarded, v[0], v.length());
        if const_loop != 14 {
            return 1;
        }
        if ref_loop != 7 {
            return 2;
        }
        if cursor != 1 or binding != 1 or guarded != 0 {
            return 3;
        }
        if v[0] != 48 or v.length() != 4 {
            return 4;
        }
        if const_binding != 1 or caught != 1 or ret != 48 or moved != 6 {
            return 5;
        }
    }
    return 0;
}
