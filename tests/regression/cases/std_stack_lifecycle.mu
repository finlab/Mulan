// std_stack_lifecycle — element lifecycle for copyable and move-only elements.
unit std_stack_lifecycle;

use cstd.stdio;
use std.stack;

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
            Stack<Tracked> s = new Stack<Tracked>();
            for i in 1..6 {
                s.push(Tracked(i));
            }
            if s.length() != 5 or live != 5 { return 1; }
            {
                Option<Tracked> top = s.peek();
                if live != 6 { return 2; }
                if not top.is_some() { return 3; }
                if (move top).unwrap().v != 5 { return 4; }
            }
            if live != 5 { return 5; }
            Option<Tracked> popped = s.pop();
            if live != 5 { return 6; }
            if (move popped).unwrap().v != 5 { return 7; }
            if live != 4 or s.length() != 4 { return 8; }

            // clone copies each element into an independent stack.
            Stack<Tracked> copy = s.clone();
            if live != 8 or copy.length() != 4 { return 9; }

            // The read cursor visits elements in LIFO order.
            int seq = 0;
            {
                auto it = s.items();
                while it.next() {
                    seq = seq * 10 + it.current().v;
                }
            }
            if seq != 4321 or live != 8 { return 10; }

            // Growth moves elements across reallocations without changing the live count.
            s.push(Tracked(7));
            for i in 8..40 {
                s.push(Tracked(i));
            }
            if s.length() != 37 or s.peek().unwrap().v != 39 { return 11; }
            if live != 37 + copy.length() { return 12; }

            // clear destroys the owned elements and keeps the storage capacity.
            const isize cap = s.capacity();
            s.clear();
            if s.length() != 0 or s.capacity() != cap or live != copy.length() { return 13; }
            s.push(Tracked(50));
            Option<Tracked> last = s.pop();
            if (move last).unwrap().v != 50 { return 14; }
            if live != copy.length() { return 15; }

            // Clone storage is independent: dropping the clone leaves s intact.
            copy.clear();
            if live != 0 { return 16; }
        }
        if live != 0 { return 17; }

        {
            Stack<MoveOnly> m = new Stack<MoveOnly>();
            for i in 0..5 {
                m.push(MoveOnly(i));
            }
            if m.length() != 5 or live != 5 { return 18; }
            if m.pop().unwrap().v != 4 { return 19; }
            if m.length() != 4 or live != 4 { return 20; }
            for i in 5..20 {
                m.push(MoveOnly(i));
            }
            if m.length() != 19 or live != 19 { return 21; }
            for ref x in m.items_mut() {
                x.v += 100;
            }
            int top = -1;
            {
                auto it = m.items();
                if it.next() { top = it.current().v; }
            }
            if top != 119 { return 22; }
            if m.pop().unwrap().v != 119 { return 23; }
            if live != 18 { return 24; }
            m.clear();
            if m.length() != 0 or live != 0 { return 25; }
        }
        if live != 0 { return 26; }
        puts(c"std stack lifecycle ok");
    }
    return 0;
}
