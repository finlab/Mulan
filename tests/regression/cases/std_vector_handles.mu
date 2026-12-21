unit std_vector_handles;

use cstd.stdio;
use std.vector;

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

interface IVis {
    int value() const;
}

class Impl : IVis {
public:
    int v;
    Impl(int x) {
        v = x;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    ~Impl() {
        // SAFETY: single-threaded test counter.
        unsafe { live -= 1; }
    }
    public int value() const { return v; }
}

type Ints = int[];
type Fn = delegate () => int;
type DynIVis = dynamic IVis;

int main() {
    // SAFETY: the test owns its counter and stdout.
    unsafe {
        {
            Vector<Widget> v = Vector<Widget>();
            for i in 1..6 {
                v.push_back(new Widget(i));
            }
            if v.length() != 5 { return 1; }
            if v[4].v != 5 { return 2; }
            if live != 5 { return 3; }
            Option<Widget> first = v.first();
            if not first.is_some() { return 4; }
            Widget fw = (move first).unwrap();
            if fw.v != 1 { return 5; }
            Option<Widget> found = v.find(lambda (const ref Widget w) => w.v == 3);
            if not found.is_some() { return 6; }
            Widget fv = (move found).unwrap();
            if fv.v != 3 { return 7; }
            Vector<Widget> copy = v.clone();
            if copy.length() != 5 or copy[0].v != 1 { return 8; }
            Widget[] arr = v.to_array();
            if arr.length() != 5 or arr[2].v != 3 { return 9; }
            Option<Widget> popped = v.pop_back();
            if not popped.is_some() { return 10; }
            Widget pw = (move popped).unwrap();
            if pw.v != 5 { return 11; }
            if live != 5 { return 12; }
            v.clear();
            if live != 5 { return 13; }
            // Handles copied out stay valid after the vector releases its own.
            if copy[0].v != 1 or arr[3].v != 4 or fw.v != 1 or pw.v != 5 { return 14; }
        }
        if live != 0 { return 15; }

        {
            Vector<Ints> v = Vector<Ints>();
            int[] a = [1, 2, 3];
            int[] b = [4, 5];
            v.push_back(a);
            v.push_back(move b);
            if v.length() != 2 { return 16; }
            Ints x = v[0];
            Ints y = v[1];
            if x.length() != 3 or y.length() != 2 or y[1] != 5 { return 17; }
            Ints[] out = v.to_array();
            if out.length() != 2 { return 18; }
            Option<Ints> popped = v.pop_back();
            if not popped.is_some() { return 19; }
            Ints tail = (move popped).unwrap();
            if tail.length() != 2 { return 20; }
            v.clear();
            Ints keep = out[0];
            if keep.length() != 3 or keep[2] != 3 { return 21; }
        }

        {
            Vector<Fn> v = Vector<Fn>();
            int bias = 7;
            v.push_back(lambda [bias] () => bias + 1);
            Fn f = v[0];
            if f() != 8 { return 22; }
            Fn[] arr = v.to_array();
            if arr.length() != 1 { return 23; }
            Fn g = arr[0];
            if g() != 8 { return 24; }
        }

        {
            Vector<Weak<Widget>> v = Vector<Weak<Widget>>();
            Widget w = new Widget(9);
            v.push_back(w);
            Weak<Widget> wk = v[0];
            Option<Widget> up = wk.upgrade();
            if not up.is_some() { return 25; }
            Widget got = (move up).unwrap();
            if got.v != 9 { return 26; }
        }
        if live != 0 { return 27; }

        {
            Vector<DynIVis> v = Vector<DynIVis>();
            DynIVis x = new Impl(11);
            v.push_back(x);
            DynIVis y = v[0];
            if y.value() != 11 { return 28; }
            v.clear();
            if y.value() != 11 { return 29; }
        }
        if live != 0 { return 30; }
        puts(c"vector handles ok");
    }
    return 0;
}
