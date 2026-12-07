unit ctor_move_arg_owned;

// A move argument to a by-value constructor parameter is still an owned copy on entry;
// the caller's reference is released exactly once (no leaked RC).

unsafe int drops;

class R {
    int v;

    R(int x) { v = x; }

    ~R() {
        // SAFETY: the test driver owns this counter.
        unsafe { drops = drops + 1; }
    }
}

class C {
    R r;

    C(R a) { r = move a; }

    ~C() { }
}

struct S {
    R r;

    S(R a) { r = move a; }
}

int main() {
    // SAFETY: the test driver owns the drop counter and its handles.
    unsafe {
        {
            R s = new R(1);
            C c = new C(move s);
            if c.r.v != 1 { return 1; }
        }
        if drops != 1 { return 2; }

        {
            R s = new R(2);
            S s2 = S(move s);
            if s2.r.v != 2 { return 3; }
        }
        if drops != 2 { return 4; }
    }
    return 0;
}
