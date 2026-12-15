unit move_param_transfer;

// `move T` parameters are references to the caller's value: the callee may move out of
// the referenced storage, but it never destroys the parameter itself. The source stays
// owned by its caller (moved-from) and is destroyed exactly once at its own scope exit.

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

R take(move R a) {
    return move a;
}

T generic_take<T>(move T a) {
    return move a;
}

class Holder {
    R take(move R a) { return move a; }

    ~Holder() { }
}

void sink(move R a, int x) { }

void consume(move R a) { }

struct Agg {
    R r;
    int n;
}

void consume_agg(move Agg a) { }

R fail(move R a) {
    // SAFETY: the test deliberately throws to exercise move-parameter cleanup.
    unsafe { throw new Boom(); }
}

int throwing() {
    // SAFETY: the test deliberately throws during argument evaluation.
    unsafe { throw new Boom(); }
}

int main() {
    // SAFETY: the test driver owns the drop counter and its handles.
    unsafe {
        {
            R s = new R(1);
            R r = take(move s);
            if r.v != 1 { return 1; }
        }
        if drops != 1 { return 2; }

        {
            R r = take(new R(2));
            if r.v != 2 { return 3; }
        }
        if drops != 2 { return 4; }

        {
            Holder h = new Holder();
            R s = new R(3);
            R r = h.take(move s);
            if r.v != 3 { return 5; }
        }
        if drops != 3 { return 6; }

        {
            R s = new R(4);
            R r = generic_take<R>(move s);
            if r.v != 4 { return 7; }
        }
        if drops != 4 { return 8; }

        {
            R s = new R(5);
            try {
                R r = fail(move s);
                if r.v != 5 { return 9; }
            } catch (Boom e) {
                // The call threw without moving out; the source is still owned here.
            }
        }
        if drops != 5 { return 10; }

        {
            R s = new R(6);
            try {
                sink(move s, throwing());
            } catch (Boom e) {
                // A later argument threw before the call; the caller still owns s.
            }
        }
        if drops != 6 { return 11; }

        {
            try {
                sink(new R(7), throwing());
            } catch (Boom e) {
                // The temporary argument is released when argument evaluation unwinds.
            }
        }
        if drops != 7 { return 12; }

        // The parameter is only a reference; each source is released by its own scope.
        for i in 0..3 {
            R s = new R(100 + i);
            consume(move s);
        }
        if drops != 10 { return 13; }

        {
            Agg x = { new R(8), 7 };
            consume_agg(move x);
            // The callee borrowed the reference; x is still alive here and owns its field.
            if drops != 10 { return 14; }
        }
        // x's scope drop releases the moved-from aggregate's field exactly once.
        if drops != 11 { return 15; }
    }
    return 0;
}
