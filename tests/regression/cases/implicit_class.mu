// implicit_class — class implicit constructors convert in the same contexts as struct
// implicit constructors; the conversion allocates a new object, and temporaries are
// released like any other class handle.
unit implicit_class;

use cstd.stdio;
use std.mem;

unsafe int live;

struct S {
    int v;
}

class Box {
public:
    int v;

    Box() {
        v = 0;
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }

    implicit Box(S s) {
        v = s.v;
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }

    ~Box() {
        // SAFETY: the test driver owns this counter.
        unsafe { live -= 1; }
    }
}

class ConstBox {
public:
    int v;
    ConstBox() { v = 0; }
    implicit ConstBox(const ref S s) { v = s.v + 1; }
}

class FromInt {
public:
    int v;
    FromInt() { v = 0; }
    implicit FromInt(int x) { v = x; }
}

class Vec {
public:
    int sum;
    int count;

    Vec() { sum = 0; count = 0; }

    implicit Vec(Elements<int> xs) {
        sum = 0;
        count = 0;
        for x in xs {
            sum += x;
            count += 1;
        }
    }
}

class GenericVec<T> where T: movable(T) {
public:
    T* data_ptr;
    isize len;
    isize cap;

    GenericVec() { data_ptr = null; len = 0; cap = 0; }

    implicit GenericVec(Elements<T> xs) {
        data_ptr = null;
        len = 0;
        cap = 0;
        // SAFETY: raw storage for the elements, constructed in the loop below.
        unsafe {
            isize n = xs.length();
            if n > 0 {
                data_ptr = alloc_object_array<T>(n);
                cap = n;
            }
            isize i = 0;
            for x in xs {
                // SAFETY: i < n and the storage has n slots.
                construct_at<T>(data_ptr + i, x);
                i += 1;
            }
            len = i;
        }
    }

    ~GenericVec() {
        // SAFETY: owns len elements in cap slots.
        unsafe {
            for i in 0..len { destroy_at<T>(data_ptr + i); }
            free_object_array<T>(data_ptr, cap);
        }
    }

    isize length() const { return len; }
}

int take(Box b) { return b.v; }
Box make(S s) { return s; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio and owns `live`.
    unsafe {
        S s = {5};
        const S cs = {6};
        if cs.v != 6 { return 1; }
        {
            Box b = s;
            if b.v != 5 { puts(c"local"); return 2; }
            if take(s) != 5 { puts(c"arg"); return 3; }
            if make(s).v != 5 { puts(c"return"); return 4; }
            Box[2] arr = [s, s];
            if arr[0].v != 5 or arr[1].v != 5 { puts(c"array"); return 5; }
            ConstBox from_const = cs;
            if from_const.v != 7 { puts(c"const ref"); return 6; }
            FromInt fi = 9;
            if fi.v != 9 { puts(c"int"); return 7; }
            Box holder = new Box(s);
            if holder.v != 5 { puts(c"explicit"); return 8; }
            Vec v = [1, 2, 3];
            if v.sum != 6 or v.count != 3 { puts(c"elements"); return 9; }
            Vec e = [];
            if e.sum != 0 or e.count != 0 { puts(c"empty"); return 10; }
            GenericVec<int> g = [4, 5];
            if g.length() != 2 { puts(c"generic"); return 11; }
            auto still_s = s;
            if still_s.v != 5 { puts(c"auto"); return 12; }
        }
        if live != 0 { puts(c"leak"); return 13; }
        puts(c"implicit class ok");
    }
    return 0;
}
