unit generic_target_more;

use cstd.stdio;

struct Box<T> {
    T v;
    Box() { }
}

Box<T> make<T>() {
    Box<T> b = Box<T>();
    return b;
}

Box<T> wrap<T>() {
    Box<T> b = make();
    return b;
}

T[] make_arr<T>() {
    return [];
}

T* make_ptr<T>(T* p) { return p; }

type BI = Box<int>;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Box<int> a = make();
        a.v = 1;
        const Box<int> cb = make();
        BI bi = make();
        Box<int> w = wrap();
        int[] arr = make_arr();
        int* p = make_ptr(null);
        if a.v != 1 or cb.v != 0 or bi.v != 0 or w.v != 0 { puts(c"values"); return 1; }
        if arr.length() != 0 { puts(c"slice"); return 2; }
        if p != null { puts(c"pointer"); return 3; }
        puts(c"generic target more ok");
    }
    return 0;
}