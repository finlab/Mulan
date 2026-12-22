// std_stack_handles — Stack<T> with handle element types (class, dynamic array, String).
unit std_stack_handles;

use cstd.stdio;
use std.stack;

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
            Stack<Widget> s = new Stack<Widget>();
            for i in 1..6 {
                s.push(new Widget(i));
            }
            if s.length() != 5 or live != 5 { return 1; }
            {
                Option<Widget> top = s.peek();
                if not top.is_some() { return 2; }
                if live != 5 { return 3; }
                Widget tw = (move top).unwrap();
                if tw.v != 5 { return 4; }
            }
            Stack<Widget> copy = s.clone();
            copy.pop();
            if s.length() != 5 or copy.length() != 4 or live != 5 { return 5; }
            Option<Widget> popped = s.pop();
            if not popped.is_some() { return 6; }
            Widget pw = (move popped).unwrap();
            if pw.v != 5 or live != 5 { return 7; }
            s.clear();
            if live != 5 { return 8; }
            // Handles copied out stay valid after the stack releases its own.
            if copy.peek().unwrap().v != 4 { return 9; }
            copy.clear();
            if live != 1 or pw.v != 5 { return 10; }
        }
        if live != 0 { return 11; }

        {
            Stack<Ints> s = new Stack<Ints>();
            int[] a = [1, 2, 3];
            int[] b = [4, 5];
            s.push(a);
            s.push(move b);
            if s.length() != 2 { return 12; }
            Ints top = s.peek().unwrap();
            if top.length() != 2 or top[1] != 5 { return 13; }
            int seq = 0;
            for const ref arr in s.items() {
                seq = seq * 10 + arr.length() as int;
            }
            if seq != 23 { return 14; }
            Option<Ints> popped = s.pop();
            if not popped.is_some() { return 15; }
            Ints tail = (move popped).unwrap();
            if tail.length() != 2 or tail[1] != 5 { return 16; }
            s.clear();
            if a.length() != 3 or a[2] != 3 { return 17; }
        }

        {
            Stack<String> s = new Stack<String>();
            s.push("alpha");
            s.push("beta");
            if s.peek().unwrap() != "beta" { return 18; }
            String top = s.pop().unwrap();
            if top != "beta" { return 19; }
            if s.pop().unwrap() != "alpha" { return 20; }
            s.push("gamma");
            Stack<String> copy = s.clone();
            s.clear();
            if copy.pop().unwrap() != "gamma" { return 21; }
        }
        puts(c"std stack handles ok");
    }
    return 0;
}
