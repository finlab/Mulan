unit std_cursors;

use cstd.stdio;
use std.cursors;
use std.interfaces;

int sum_cursor<T>(T cursor) where T: ICursor<int> {
    int total = 0;
    for value in cursor {
        total += value;
    }
    return total;
}

struct RefCursorInt : IRefCursor<int> {
    int[3] data;
    int index;

    bool next() {
        if index >= 3 { return false; }
        index += 1;
        return true;
    }
    ref int current() { return data[index - 1]; }
}

int bump_ref<T>(ref T cursor) where T: IRefCursor<int> {
    int total = 0;
    // SAFETY: the cursor owns its inline array; no borrow escapes this loop.
    unsafe {
        for ref value in cursor {
            value += 1;
            total += value;
        }
    }
    return total;
}

struct ConstRefCursorInt : IConstRefCursor<int> {
    int[3] data;
    int index;

    bool next() {
        if index >= 3 { return false; }
        index += 1;
        return true;
    }
    const ref int current() { return data[index - 1]; }
}

int read_const_ref<T>(T cursor) where T: IConstRefCursor<int> {
    int total = 0;
    // SAFETY: the cursor owns its inline array; no borrow escapes this loop.
    unsafe {
        for const ref value in cursor {
            total += value;
        }
    }
    return total;
}

struct Box : IIndex<int> {
    int[3] data;

    Box() {
        data[0] = 1;
        data[1] = 2;
        data[2] = 3;
    }
    isize length() const { return 3; }
    int operator[](isize i) const { return data[i]; }
    ref int operator[](isize i) { return data[i]; }
}

int sum_const_index<T>(const ref T items) where T: IConstIndex<int> {
    int total = 0;
    for i in 0..items.length() {
        total += items[i];
    }
    return total;
}

int bump_index<T>(ref T items) where T: IIndex<int> {
    int total = 0;
    for i in 0..items.length() {
        items[i] = items[i] + 1;
        total += items[i];
    }
    return total;
}

int main() {
    int counter = 1;
    Cursor<int> cursor = Cursor<int>(lambda [counter] () => {
        if counter > 3 { return None; }
        const int value = counter;
        counter += 1;
        return Some(value);
    });
    if sum_cursor(cursor) != 6 { return 1; }

    // Copying the adapter shares the closure environment (delegate semantics).
    Cursor<int> copy = cursor;
    if sum_cursor(copy) != 0 { return 2; }

    int base = 1;
    Cursor<int> second = Cursor<int>(lambda [base] () => {
        if base > 2 { return None; }
        const int value = base * 10;
        base += 1;
        return Some(value);
    });
    if sum_cursor(second) != 30 { return 3; }
    if counter != 1 or base != 1 { return 10; }

    RefCursorInt refs = {};
    refs.data[0] = 4;
    refs.data[1] = 5;
    refs.data[2] = 6;
    if bump_ref(refs) != 18 { return 4; }
    if refs.data[0] != 5 or refs.data[2] != 7 { return 5; }

    ConstRefCursorInt const_refs = {};
    const_refs.data[0] = 2;
    const_refs.data[1] = 3;
    const_refs.data[2] = 4;
    if read_const_ref(const_refs) != 9 { return 6; }

    Box box = Box();
    if sum_const_index<Box>(box) != 6 { return 7; }
    if bump_index<Box>(box) != 9 { return 8; }
    if box.data[0] != 2 or box.data[2] != 4 { return 9; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"std cursors ok"); }
    return 0;
}
