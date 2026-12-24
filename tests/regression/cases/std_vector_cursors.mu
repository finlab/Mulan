unit std_vector_cursors;

use cstd.stdio;
use std.vector;
use std.cursors;
use std.algorithm;

unsafe int inspected;
unsafe int seen_sum;

VectorItemsCursor<int> make_detached() {
    Vector<int> v = [7, 8];
    return v.items();
}

int read_const(const ref Vector<int> v) {
    int total = 0;
    VectorItemsCursor<int> it = v.items();
    while it.next() {
        total += it.current();
    }
    return total;
}

int main() {
    Vector<int> nums = [1, 2, 3, 4, 5, 6];
    int[] evens = nums.items()
        .filter(lambda (const ref int x) => x % 2 == 0)
        .map(lambda (const ref int x) => x * 10)
        .to_array();
    if evens.length() != 3 or evens[0] != 20 or evens[2] != 60 { return 1; }

    int[] window = nums.items().skip(1).take(3)
        .map(lambda (const ref int x) => x + 1).to_array();
    if window.length() != 3 or window[0] != 3 or window[2] != 5 { return 2; }
    if nums.items().take_while(lambda (const ref int x) => x < 4).count() != 3 { return 3; }
    if nums.items().skip_while(lambda (const ref int x) => x < 4).count() != 3 { return 4; }
    if nums.items().skip_while(lambda (const ref int x) => x < 10).count() != 0 { return 5; }

    // SAFETY: single-threaded test driver; counters are only touched here.
    unsafe {
        inspected = 0;
        seen_sum = 0;
    }
    if nums.items().take(2)
        .inspect(lambda (const ref int x) => {
            // SAFETY: single-threaded test driver updates its counter.
            unsafe { inspected += x; }
        }).count() != 2 { return 6; }
    // SAFETY: read back the test driver counter.
    int inspected_total = unsafe { inspected };
    if inspected_total != 3 { return 7; }

    if nums.items().fold(0, lambda (int acc, const ref int x) => acc + x) != 21 { return 8; }
    if not nums.items().any(lambda (const ref int x) => x == 6) { return 9; }
    if nums.items().any(lambda (const ref int x) => x > 10) { return 10; }
    if not nums.items().all(lambda (const ref int x) => x > 0) { return 11; }
    if nums.items().all(lambda (const ref int x) => x < 6) { return 12; }
    if nums.items().find_index(lambda (const ref int x) => x == 4).unwrap() != 3 { return 13; }
    if nums.items().find_index(lambda (const ref int x) => x == 99).is_some() { return 14; }
    nums.items().for_each(lambda (const ref int x) => {
        // SAFETY: single-threaded test driver updates its counter.
        unsafe { seen_sum += x; }
    });
    // SAFETY: read back the test driver counter.
    int seen_total = unsafe { seen_sum };
    if seen_total != 21 { return 15; }

    // Value cursor chain and terminal algorithms.
    int counter = 1;
    Cursor<int> values = Cursor<int>(lambda [counter] () => {
        if counter > 4 { return None; }
        const int value = counter;
        counter += 1;
        return Some(value * value);
    });
    int[] odd = values
        .filter(lambda (const ref int x) => x % 2 == 1)
        .map(lambda (int x) => x + 1)
        .to_array();
    if odd.length() != 2 or odd[0] != 2 or odd[1] != 10 { return 16; }

    // Const view and guarded borrowing.
    if read_const(nums) != 21 { return 17; }
    {
        Vector<int> g = [1, 2, 3];
        {
            VectorItemsMutCursor<int> m = g.items_mut();
            if m.next() { m.current() = 10; }
            int read_conflict = 0;
            try { auto r = g.items(); } catch (BorrowConflictException e) { read_conflict = 1; }
            int struct_conflict = 0;
            try { g.clear(); } catch (BorrowConflictException e) { struct_conflict = 1; }
            if read_conflict != 1 or struct_conflict != 1 { return 18; }
        }
        {
            VectorItemsCursor<int> r1 = g.items();
            {
                VectorItemsCursor<int> r2 = r1;
                if not r2.next() or r2.current() != 10 { return 19; }
            }
            int conflict = 0;
            try { g.pop_back(); } catch (BorrowConflictException e) { conflict = 1; }
            if conflict != 1 { return 20; }
            if not r1.next() or r1.current() != 10 { return 21; }
            if not r1.next() or r1.current() != 2 { return 22; }
            int mut_conflict = 0;
            try { auto m2 = g.items_mut(); } catch (BorrowConflictException e) { mut_conflict = 1; }
            if mut_conflict != 1 { return 23; }
        }
        {
            VectorItemsCursor<int> r1 = g.items();
            VectorItemsCursor<int> r2 = move r1;
            int conflict = 0;
            try { g.clear(); } catch (BorrowConflictException e) { conflict = 1; }
            if conflict != 1 { return 24; }
            if not r2.next() or r2.current() != 10 { return 25; }
        }
        g.pop_back();
        {
            VectorItemsMutCursor<int> m = g.items_mut();
            while m.next() {
                m.current() += 1;
            }
        }
        if g[0] != 11 or g[1] != 3 { return 26; }
    }

    // The cursor keeps the vector state alive after the handle is gone.
    {
        VectorItemsCursor<int> keep = make_detached();
        if not keep.next() or keep.current() != 7 { return 27; }
        if not keep.next() or keep.current() != 8 { return 28; }
        if keep.next() { return 29; }
    }

    // SAFETY: test driver writes to stdout through C stdio.
    unsafe { puts(c"std vector cursors ok"); }
    return 0;
}
