unit move_param_owned;

// A by-value handle parameter owns its copy: passing a handle and moving it out of the
// parameter must not steal the caller's reference or leave a dangling field behind.

unsafe int drops;

class R {
    int v;

    R(int x) { v = x; }

    ~R() {
        // SAFETY: the test driver owns this counter.
        unsafe { drops = drops + 1; }
    }
}

const class Boom : Exception { }

R take(R a) {
    return move a;
}

R fail(R a) {
    // SAFETY: the test deliberately throws to exercise parameter cleanup on unwind.
    unsafe { throw new Boom(); }
}

R pick(R a, bool yes) {
    if yes { return move a; }
    return new R(7);
}

unsafe int holder_drops;

class ThrowingHolder {
    R r;

    ThrowingHolder(R a) {
        r = move a;
        // SAFETY: the test deliberately throws after storing the parameter.
        unsafe { throw new Boom(); }
    }

    ~ThrowingHolder() {
        // SAFETY: the test driver owns this counter.
        unsafe { holder_drops = holder_drops + 1; }
    }
}

struct Holder {
    R first;

    Holder(R a) { first = move a; }
}

struct InitHolder {
    R first;

    InitHolder(R a) : first(move a) {}
}

int main() {
    // SAFETY: the test driver owns the drop counter and its handles.
    unsafe {
        {
            R s = new R(1);
            R r = take(s);
            if r.v != 1 { return 1; }
            // The caller's handle is unchanged by the callee's move.
            if s.v != 1 { return 2; }
        }
        if drops != 1 { return 3; }

        {
            R r = take(new R(2));
            if r.v != 2 { return 4; }
        }
        if drops != 2 { return 5; }

        {
            Holder h = Holder(new R(3));
            if h.first.v != 3 { return 6; }
        }
        if drops != 3 { return 7; }

        {
            InitHolder h = InitHolder(new R(4));
            if h.first.v != 4 { return 8; }
        }
        if drops != 4 { return 9; }

        try {
            R r = fail(new R(5));
            if r.v != 5 { return 10; }
        } catch (Boom e) {
            // The parameter and the temporary argument are released while unwinding.
        }
        if drops != 5 { return 11; }

        {
            R s = new R(6);
            R x = pick(s, true);
            if x.v != 6 { return 12; }
            R y = pick(s, false);
            if y.v != 7 { return 13; }
            if s.v != 6 { return 14; }
        }
        if drops != 7 { return 15; }

        try {
            ThrowingHolder h = new ThrowingHolder(new R(8));
            if h.r.v != 8 { return 16; }
        } catch (Boom e) {
            // A throwing constructor releases the field and the parameter exactly once.
        }
        if holder_drops != 0 { return 17; }
        if drops != 8 { return 18; }
    }
    return 0;
}
