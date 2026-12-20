unit std_vector_lifecycle;

use cstd.stdio;
use std.vector;

unsafe int live;

struct Tracked {
    public int v;
    Tracked() {
        v = 0;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    Tracked(int x) {
        v = x;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    Tracked(const ref Tracked o) {
        v = o.v;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    Tracked(move Tracked o) {
        v = o.v;
        o.v = -1;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    void operator=(const ref Tracked o) { v = o.v; }
    void operator=(move Tracked o) { v = o.v; o.v = -1; }
    ~Tracked() {
        // SAFETY: single-threaded test counter.
        unsafe { live -= 1; }
    }
}

nocopy struct MoveOnly {
    public int v;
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
    // SAFETY: the single-threaded test driver owns its counters.
    unsafe {
        {
            Vector<Tracked> v = new Vector<Tracked>();
            for i in 1..6 {
                v.push_back(Tracked(i));
            }
            if v.length() != 5 or v[4].v != 5 { return 1; }
            if live != v.length() { return 2; }
            Option<Tracked> popped = v.pop_back();
            if live != v.length() + 1 { return 3; }
            if (move popped).unwrap().v != 5 { return 4; }
            v.insert_at(1, Tracked(99));
            v.remove_at(2);
            v.swap_remove_at(0);
            v.retain(lambda (const ref Tracked x) => x.v != 4);
            Vector<Tracked> tail = v.split_off(1);
            Vector<Tracked> copy = tail.clone();
            if live != v.length() + tail.length() + copy.length() { return 5; }
            tail.clear();
            v.clear();
            if live != copy.length() { return 6; }
        }
        if live != 0 { return 7; }

        {
            Vector<MoveOnly> m = new Vector<MoveOnly>();
            for i in 0..5 {
                m.push_back(MoveOnly(i));
            }
            if m.length() != 5 { return 8; }
            m.insert_at(2, MoveOnly(9));
            if m.remove_at(2).v != 9 { return 9; }
            if m.pop_back().unwrap().v != 4 { return 10; }
            if m.swap_remove_at(0).v != 0 { return 11; }
            m.retain(lambda (const ref MoveOnly x) => x.v != 2);
            Vector<MoveOnly> tail = m.split_off(1);
            if tail.length() != 1 { return 12; }
            m.truncate(0);
            if live != 1 { return 13; }
        }
        if live != 0 { return 14; }
        puts(c"std vector lifecycle ok");
    }
    return 0;
}
