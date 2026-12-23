// std_deque_handles — Deque<T> with handle element types (class, dynamic array, String).
unit std_deque_handles;

use cstd.stdio;
use std.deque;

unsafe int live;

class Widget {
public:
    int v;
    Widget(int x) {
        v = x;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    ~Widget() {
        // SAFETY: single-threaded test counter.
        unsafe { live -= 1; }
    }
}

type Ints = int[];

int main() {
    // SAFETY: the test owns its counter and stdout.
    unsafe {
        {
            Deque<Widget> d = new Deque<Widget>();
            for i in 1..6 {
                d.push_back(new Widget(i));
            }
            d.push_front(new Widget(0));
            if d.length() != 6 or live != 6 { return 1; }
            {
                Option<Widget> front = d.first();
                if not front.is_some() { return 2; }
                if (move front).unwrap().v != 0 { return 3; }
            }
            if live != 6 { return 4; }
            Deque<Widget> copy = d.clone();
            copy.pop_front();
            copy.pop_back();
            if d.length() != 6 or copy.length() != 4 or live != 6 { return 5; }
            Option<Widget> popped = d.pop_front();
            if not popped.is_some() { return 6; }
            Widget pw = (move popped).unwrap();
            if pw.v != 0 or live != 6 { return 7; }
            d.clear();
            if live != 5 { return 8; }
            if copy[0].v != 1 or copy[3].v != 4 { return 9; }
            copy.clear();
            if live != 1 or pw.v != 0 { return 10; }
        }
        if live != 0 { return 11; }

        {
            Deque<Ints> d = new Deque<Ints>();
            int[] a = [1, 2, 3];
            int[] b = [4, 5];
            d.push_back(a);
            d.push_front(move b);
            if d.length() != 2 { return 12; }
            Ints first = d.first().unwrap();
            if first.length() != 2 or first[1] != 5 { return 13; }
            int seq = 0;
            for const ref arr in d.items() {
                seq = seq * 10 + arr.length() as int;
            }
            if seq != 23 { return 14; }
            Option<Ints> popped = d.pop_back();
            if not popped.is_some() { return 15; }
            Ints tail = (move popped).unwrap();
            if tail.length() != 3 or tail[2] != 3 { return 16; }
            d.clear();
            if a.length() != 3 or a[2] != 3 { return 17; }
        }

        {
            Deque<String> d = new Deque<String>();
            d.push_back("alpha");
            d.push_back("beta");
            d.push_front("zero");
            if d.first().unwrap() != "zero" { return 18; }
            if d.last().unwrap() != "beta" { return 19; }
            String front = d.pop_front().unwrap();
            if front != "zero" { return 20; }
            if d.pop_back().unwrap() != "beta" { return 21; }
            if d.pop_front().unwrap() != "alpha" { return 22; }
            d.push_back("gamma");
            Deque<String> copy = d.clone();
            d.clear();
            if copy.pop_front().unwrap() != "gamma" { return 23; }
        }
        puts(c"std deque handles ok");
    }
    return 0;
}
