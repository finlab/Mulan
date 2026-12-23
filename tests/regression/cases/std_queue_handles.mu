// std_queue_handles — Queue<T> with handle element types (class, dynamic array, String).
unit std_queue_handles;

use cstd.stdio;
use std.queue;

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
            Queue<Widget> q = new Queue<Widget>();
            for i in 1..6 {
                q.push(new Widget(i));
            }
            if q.length() != 5 or live != 5 { return 1; }
            {
                Option<Widget> front = q.peek();
                if not front.is_some() { return 2; }
                if live != 5 { return 3; }
                Widget fw = (move front).unwrap();
                if fw.v != 1 { return 4; }
            }
            if live != 5 { return 5; }
            Queue<Widget> copy = q.clone();
            copy.pop();
            if q.length() != 5 or copy.length() != 4 or live != 5 { return 6; }
            Option<Widget> popped = q.pop();
            if not popped.is_some() { return 7; }
            Widget pw = (move popped).unwrap();
            if pw.v != 1 or live != 5 { return 8; }
            q.clear();
            if live != 5 { return 9; }
            if copy.peek().unwrap().v != 2 { return 10; }
            copy.clear();
            if live != 1 or pw.v != 1 { return 11; }
        }
        if live != 0 { return 12; }

        {
            Queue<Ints> q = new Queue<Ints>();
            int[] a = [1, 2, 3];
            int[] b = [4, 5];
            q.push(a);
            q.push(move b);
            if q.length() != 2 { return 13; }
            Ints front = q.peek().unwrap();
            if front.length() != 3 or front[2] != 3 { return 14; }
            int seq = 0;
            for const ref arr in q.items() {
                seq = seq * 10 + arr.length() as int;
            }
            if seq != 32 { return 15; }
            Option<Ints> popped = q.pop();
            if not popped.is_some() { return 16; }
            Ints head = (move popped).unwrap();
            if head.length() != 3 or head[2] != 3 { return 17; }
            q.clear();
            if a.length() != 3 or a[2] != 3 { return 18; }
        }

        {
            Queue<String> q = new Queue<String>();
            q.push("alpha");
            q.push("beta");
            if q.peek().unwrap() != "alpha" { return 19; }
            String head = q.pop().unwrap();
            if head != "alpha" { return 20; }
            if q.pop().unwrap() != "beta" { return 21; }
            q.push("gamma");
            Queue<String> copy = q.clone();
            q.clear();
            if copy.pop().unwrap() != "gamma" { return 22; }
        }
        puts(c"std queue handles ok");
    }
    return 0;
}
