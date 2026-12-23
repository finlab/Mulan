// std_deque_lifecycle — element lifecycle for copyable and move-only elements.
unit std_deque_lifecycle;

use cstd.stdio;
use std.deque;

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
            Deque<Tracked> d = new Deque<Tracked>();
            for i in 1..6 {
                d.push_back(Tracked(i));
            }
            if d.length() != 5 or live != 5 { return 1; }
            {
                Option<Tracked> front = d.first();
                if live != 6 { return 2; }
                if not front.is_some() { return 3; }
                if (move front).unwrap().v != 1 { return 4; }
            }
            if live != 5 { return 5; }
            d.push_front(Tracked(0));
            if d.length() != 6 or live != 6 { return 6; }
            Option<Tracked> popped_front = d.pop_front();
            if live != 6 { return 7; }
            if (move popped_front).unwrap().v != 0 { return 8; }
            if live != 5 { return 9; }
            Option<Tracked> popped_back = d.pop_back();
            if (move popped_back).unwrap().v != 5 { return 10; }
            if live != 4 or d.length() != 4 { return 11; }

            // clone copies each element into an independent deque.
            Deque<Tracked> copy = d.clone();
            if live != 8 or copy.length() != 4 { return 12; }

            // The read cursor visits elements in logical order.
            int seq = 0;
            {
                auto it = d.items();
                while it.next() {
                    seq = seq * 10 + it.current().v;
                }
            }
            if seq != 1234 or live != 8 { return 13; }

            // Growth moves elements across reallocations without changing the live count.
            // The growth happens with head advanced, exercising the wraparound unwrap.
            for i in 6..40 {
                d.push_back(Tracked(i));
            }
            if d.length() != 38 or d[37].v != 39 { return 14; }
            if live != 38 + copy.length() { return 15; }
            for i in 0..4 {
                d.push_front(Tracked(100 + i));
            }
            if d.length() != 42 or d[0].v != 103 or d[41].v != 39 { return 16; }
            if live != 42 + copy.length() { return 17; }

            // insert_at / remove_at move elements but keep the live count balanced.
            d.insert_at(1, Tracked(50));
            if d.length() != 43 or d[1].v != 50 { return 18; }
            {
                Tracked removed = d.remove_at(1);
                if removed.v != 50 { return 19; }
            }
            if d.length() != 42 or live != 42 + copy.length() { return 20; }

            // retain destroys the dropped elements.
            d.retain(lambda (const ref Tracked x) => x.v >= 100);
            if d.length() != 4 or d[0].v != 103 or d[3].v != 100 { return 21; }
            if live != 4 + copy.length() { return 22; }

            // split_off moves the tail into a new deque.
            Deque<Tracked> tail = d.split_off(2);
            if d.length() != 2 or tail.length() != 2 or live != 4 + copy.length() { return 23; }
            if d[0].v != 103 or tail[0].v != 101 { return 24; }

            // clear destroys the owned elements and keeps the storage capacity.
            const isize cap = d.capacity();
            d.clear();
            if d.length() != 0 or d.capacity() != cap { return 25; }
            if live != 2 + copy.length() { return 26; }
            d.push_back(Tracked(50));
            Option<Tracked> last = d.pop_back();
            if (move last).unwrap().v != 50 { return 27; }
            if live != 2 + copy.length() { return 28; }

            copy.clear();
            if live != 2 { return 29; }
            tail.clear();
            if live != 0 { return 30; }
        }
        if live != 0 { return 31; }

        {
            Deque<MoveOnly> m = new Deque<MoveOnly>();
            for i in 0..5 {
                m.push_back(MoveOnly(i));
            }
            m.push_front(MoveOnly(9));
            if m.length() != 6 or live != 6 { return 32; }
            if m.pop_front().unwrap().v != 9 { return 33; }
            if m.pop_back().unwrap().v != 4 { return 34; }
            if m.length() != 4 or live != 4 { return 35; }
            for i in 5..20 {
                m.push_back(MoveOnly(i));
            }
            if m.length() != 19 or live != 19 { return 36; }
            for ref x in m.items_mut() {
                x.v += 100;
            }
            if m[0].v != 100 or m[18].v != 119 { return 37; }
            if m.pop_front().unwrap().v != 100 { return 38; }
            if live != 18 { return 39; }
            m.insert_at(2, MoveOnly(7));
            if m.length() != 19 or live != 19 { return 40; }
            if m.remove_at(2).v != 7 { return 41; }
            if live != 18 { return 42; }
            m.clear();
            if m.length() != 0 or live != 0 { return 43; }
        }
        if live != 0 { return 44; }
        puts(c"std deque lifecycle ok");
    }
    return 0;
}
