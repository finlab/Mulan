unit generic_recursive;

use cstd.stdio;

// An instance can refer to itself through a class handle, a self pointer, a mutually
// recursive pair of generic structs (via pointers), and a recursive variant.
class N<T> {
    public N<T> next;
    public T v;

    N() { }
}

struct A<T> {
    B<T>* b;
    T v;

    A() { }
}

struct B<T> {
    A<T>* a;
    T v;

    B() { }
}

variant Tree<T> {
    Leaf T;
    Node Tree<T>*;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        N<int> n = new N<int>();
        n.next = n;
        n.v = 1;
        if n.next.v != 1 { puts(c"class"); return 1; }
        // Break the self-reference: the cycle is a leak by design and this test only
        // exercises recursive layouts.
        n.next = null;

        A<int> a = A<int>();
        B<int> b = B<int>();
        a.b = &b;
        b.a = &a;
        a.v = 3;
        b.v = 4;
        if a.b->v + b.a->v != 7 { puts(c"mutual"); return 2; }

        Tree<int> t = Tree<int>.Leaf(5);
        int got = 0;
        match t {
            Tree<int>.Leaf(v): { got = v; }
            Tree<int>.Node(_): { }
        }
        if got != 5 { puts(c"variant"); return 3; }

        puts(c"generic recursive ok");
    }
    return 0;
}
