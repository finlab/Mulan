unit box_core;

use cstd.stdio;
use std.mem;

// Box<T> is a pure library unique-ownership value (13 S13.2.R01): one pointer, move-only,
// explicit value/with/borrow/get/into_inner accessors, allocation through std.mem object
// storage. It is provided by the implicit prelude (std.core.utils), so no explicit use is
// needed for Box/Void/Option/Result helpers.

unsafe int frees;
unsafe int node_dtors;

nocopy struct Res {
    int* p;
    Res() { p = null; }
    Res(int v) {
        p = mu_alloc(8) as int*;
        // SAFETY: storage allocated above.
        unsafe { p[0] = v; }
    }
    Res(move Res o) {
        p = o.p;
        o.p = null;
    }
    void operator=(move Res o) {
        if p != null {
            // SAFETY: this value owns the buffer.
            unsafe { mu_free(p as void*); }
        }
        p = o.p;
        o.p = null;
    }
    ~Res() {
        if p != null {
            // SAFETY: this value owns the buffer.
            unsafe { mu_free(p as void*); }
            p = null;
            // SAFETY: test-driver counter owned by this unit.
            unsafe { frees += 1; }
        }
    }
}

nocopy struct Node {
    int value;
    Option<Box<Node>> next;

    Node(int v, Option<Box<Node>> tail) {
        value = v;
        next = move tail;
    }
    Node(move Node o) {
        value = o.value;
        next = move o.next;
    }
    void operator=(move Node o) {
        value = o.value;
        next = move o.next;
    }
    ~Node() {
        // SAFETY: test-driver counter owned by this unit.
        unsafe { node_dtors += 1; }
    }
}

Box<Node> make_node(int v, Option<Box<Node>> tail) {
    return Box<Node>(Node(v, move tail));
}

int main() {
    // SAFETY: test driver owns counters and buffers.
    unsafe {
        {
            Box<int> b = Box<int>(10);
            if b.value() != 10 { puts(c"value bad"); return 1; }
            int seen = b.with(lambda (ref int x) => { x += 5; return x; });
            if seen != 15 or b.value() != 15 { puts(c"with bad"); return 2; }
            {
                ref int r = b.borrow();
                r += 2;
            }
            if b.value() != 17 { puts(c"borrow bad"); return 3; }
            // SAFETY: pointer used only while the Box remains live.
            unsafe {
                int* p = b.get();
                if *p != 17 { puts(c"get bad"); return 4; }
            }
            Box<int> moved = move b;
            if moved.value() != 17 { puts(c"move bad"); return 5; }
            int extracted = (move moved).into_inner();
            if extracted != 17 { puts(c"into_inner bad"); return 6; }
        }

        // Move assignment releases the old value; each owned Res is destroyed once.
        {
            Box<Res> a = Box<Res>(Res(4));
            Box<Res> b = Box<Res>(Res(5));
            a = move b;
            if a.value().p[0] != 5 { puts(c"assign bad"); return 7; }
        }
        if frees != 2 { printf(c"assign frees %d\n", frees); return 8; }

        // into_inner transfers the value out and frees only the moved-from shell.
        {
            Box<Res> c = Box<Res>(Res(6));
            Res inner = (move c).into_inner();
            if inner.p[0] != 6 { puts(c"inner bad"); return 9; }
            if frees != 2 { puts(c"premature inner free"); return 10; }
        }
        if frees != 3 { printf(c"inner frees %d\n", frees); return 11; }

        // Nested Box and zero-sized payload layout/ownership.
        {
            Box<Box<int>> nested = Box<Box<int>>(Box<int>(42));
            if nested.value().value() != 42 { puts(c"nested bad"); return 12; }
            Box<int> item = (move nested).into_inner();
            if item.value() != 42 { puts(c"nested inner bad"); return 13; }
        }
        {
            Void v = Void();
            Box<Void> z = Box<Void>(v);
            if sizeof(Box<Void>) != sizeof(void*) { puts(c"zst layout bad"); return 14; }
        }

        // Recursive type through Box/Option<Box<Node>>; each Node temporary and owned Node
        // is destroyed exactly once when the chain drops.
        {
            Box<Node> inner = make_node(1, None);
            Box<Node> outer = make_node(2, Some(move inner));
            if outer.value().value != 2 { puts(c"node value bad"); return 15; }
            if outer.value().next.is_none() { puts(c"node next bad"); return 16; }
        }
        if node_dtors != 4 { printf(c"node dtors %d\n", node_dtors); return 17; }

        puts(c"box core ok");
    }
    return 0;
}
