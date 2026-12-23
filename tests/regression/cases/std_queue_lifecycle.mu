// std_queue_lifecycle — element lifecycle for copyable and move-only elements.
unit std_queue_lifecycle;

use cstd.stdio;
use std.queue;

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
            Queue<Tracked> q = new Queue<Tracked>();
            for i in 1..6 {
                q.push(Tracked(i));
            }
            if q.length() != 5 or live != 5 { return 1; }
            {
                Option<Tracked> front = q.peek();
                if live != 6 { return 2; }
                if not front.is_some() { return 3; }
                if (move front).unwrap().v != 1 { return 4; }
            }
            if live != 5 { return 5; }
            Option<Tracked> popped = q.pop();
            if live != 5 { return 6; }
            if (move popped).unwrap().v != 1 { return 7; }
            if live != 4 or q.length() != 4 { return 8; }

            // clone copies each element into an independent queue.
            Queue<Tracked> copy = q.clone();
            if live != 8 or copy.length() != 4 { return 9; }

            // The read cursor visits elements in FIFO order.
            int seq = 0;
            {
                auto it = q.items();
                while it.next() {
                    seq = seq * 10 + it.current().v;
                }
            }
            if seq != 2345 or live != 8 { return 10; }

            // Growth moves elements across reallocations without changing the live count,
            // with the head advanced past the block end (wraparound unwrap).
            for i in 6..40 {
                q.push(Tracked(i));
            }
            if q.length() != 38 or live != 38 + copy.length() { return 11; }
            int first_seen = -1;
            {
                auto it = q.items();
                if it.next() { first_seen = it.current().v; }
            }
            if first_seen != 2 { return 12; }

            // clear destroys the owned elements and keeps the storage capacity.
            const isize cap = q.capacity();
            q.clear();
            if q.length() != 0 or q.capacity() != cap { return 13; }
            if live != copy.length() { return 14; }
            q.push(Tracked(50));
            Option<Tracked> last = q.pop();
            if (move last).unwrap().v != 50 { return 15; }
            if live != copy.length() { return 16; }

            // Clone storage is independent: dropping the clone leaves q intact.
            copy.clear();
            if live != 0 { return 17; }
        }
        if live != 0 { return 18; }

        {
            Queue<MoveOnly> m = new Queue<MoveOnly>();
            for i in 0..5 {
                m.push(MoveOnly(i));
            }
            if m.length() != 5 or live != 5 { return 19; }
            if m.pop().unwrap().v != 0 { return 20; }
            if m.length() != 4 or live != 4 { return 21; }
            for i in 5..20 {
                m.push(MoveOnly(i));
            }
            if m.length() != 19 or live != 19 { return 22; }
            for ref x in m.items_mut() {
                x.v += 100;
            }
            int front = -1;
            {
                auto it = m.items();
                if it.next() { front = it.current().v; }
            }
            if front != 101 { return 23; }
            if m.pop().unwrap().v != 101 { return 24; }
            if live != 18 { return 25; }
            m.clear();
            if m.length() != 0 or live != 0 { return 26; }
        }
        if live != 0 { return 27; }
        puts(c"std queue lifecycle ok");
    }
    return 0;
}
