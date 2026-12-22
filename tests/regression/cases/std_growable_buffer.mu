unit std_growable_buffer;

use cstd.stdio;
use std.mem;

unsafe int live;

nocopy struct MoveOnly {
    int v;
    MoveOnly(int x) {
        v = x;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    MoveOnly(move MoveOnly o) {
        v = o.v;
        o.v = -1;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    void operator=(move MoveOnly o) { v = o.v; o.v = -1; }
    ~MoveOnly() {
        // SAFETY: single-threaded test counter.
        unsafe { live -= 1; }
    }
}

int main() {
    // SAFETY: single-threaded test driver.
    unsafe {
        GrowableBuffer<int> b = GrowableBuffer<int>(4);
        if b.capacity() < 4 or b.length() != 0 or not b.is_empty() { return 1; }
        for i in 0..8 { b.push_back(i * 10); }
        if b.length() != 8 or b.capacity() < 8 { return 2; }
        b.insert_at(1, 5);
        if b.remove_at(2) != 10 { return 3; }
        b.swap_remove_at(0);
        if b.first().unwrap() != 70 or b.last().unwrap() != 60 { return 4; }
        b.retain(lambda (const ref int x) => x % 2 == 0);
        if b.length() != 6 { return 5; }
        GrowableBuffer<int> copy = b.clone();
        int[] arr = copy.to_array();
        if arr.length() != 6 or arr[0] != 70 or arr[5] != 60 { return 6; }
        GrowableBuffer<int> tail = b.split_off(1);
        if b.length() != 1 or tail.length() != 5 or tail.first().unwrap() != 20 { return 7; }
        b.shrink_to_fit();
        if b.capacity() != 1 { return 8; }
        b.truncate(0);
        if b.length() != 0 { return 8; }
        b.shrink_to_fit();
        if b.capacity() != 0 { return 8; }

        GrowableBuffer<int> taken = GrowableBuffer<int>();
        taken.push_back(1);
        taken.push_back(2);
        int[] owned = (move taken).into_array();
        if owned.length() != 2 or owned[0] != 1 or owned[1] != 2 { return 9; }

        GrowableBuffer<int> empty = GrowableBuffer<int>();
        int[] none = (move empty).into_array();
        if none.length() != 0 { return 10; }

        {
            GrowableBuffer<MoveOnly> m = GrowableBuffer<MoveOnly>();
            for i in 0..4 { m.push_back(MoveOnly(i)); }
            if live != 4 { return 11; }
            MoveOnly[] moved = (move m).into_array();
            if moved.length() != 4 or moved[0].v != 0 or moved[3].v != 3 { return 12; }
            if live != 4 { return 13; }
        }
        if live != 0 { return 14; }

        MoveOnly[] empty_moved = [];
        {
            GrowableBuffer<MoveOnly> em = GrowableBuffer<MoveOnly>();
            empty_moved = (move em).into_array();
        }
        if empty_moved.length() != 0 or live != 0 { return 15; }

        puts(c"std growable buffer ok");
    }
    return 0;
}
