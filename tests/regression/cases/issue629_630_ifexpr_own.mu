unit issue629_630_ifexpr_own;

use cstd.stdio;

unsafe int ctor_count = 0;
unsafe int dtor_count = 0;
unsafe int copy_count = 0;
unsafe int move_count = 0;

struct Tracker {
    int id;
    Tracker(int x) { id = x; // SAFETY: test counters only.
        unsafe { ctor_count += 1; } }
    Tracker(const ref Tracker o) { id = o.id; // SAFETY: test counters only.
        unsafe { copy_count += 1; ctor_count += 1; } }
    Tracker(move Tracker o) { id = o.id; o.id = -1; // SAFETY: test counters only.
        unsafe { move_count += 1; ctor_count += 1; } }
    void operator=(const ref Tracker o) { id = o.id; // SAFETY: test counters only.
        unsafe { copy_count += 1; } }
    void operator=(move Tracker o) { id = o.id; o.id = -1; // SAFETY: test counters only.
        unsafe { move_count += 1; } }
    ~Tracker() { // SAFETY: test counters only.
        unsafe { dtor_count += 1; } }
}

int live() {
    // SAFETY: counters only.
    // SAFETY: test counters only.
        unsafe { return ctor_count - dtor_count; }
}

void report(int tag) {
    // SAFETY: stdout only.
    unsafe {
        printf(c"[%d] c=%d d=%d cp=%d mv=%d live=%d\n", tag, ctor_count, dtor_count, copy_count, move_count, live());
        fflush(null);
    }
}

Tracker make_tracker(int v) {
    Tracker t = Tracker(v);
    return t;
}

void reset() {
    // SAFETY: counters only.
    // SAFETY: test counters only.
        unsafe { ctor_count = 0; dtor_count = 0; copy_count = 0; move_count = 0; }
}

int main() {
    // Case 1: branch local returned as value.
    reset();
    {
        Tracker r = if true {
            Tracker t = Tracker(7);
            t;
        } else {
            Tracker u = Tracker(8);
            u;
        };
        report(1);
        if r.id == 7 { report(11); }
    }
    report(12);

    // Case 2: return from inside branch drops locals.
    reset();
    {
        Tracker r = if true {
            Tracker a = Tracker(1);
            Tracker b = Tracker(2);
            b;
        } else {
            Tracker c = Tracker(3);
            c;
        };
        report(2);
    }
    report(21);

    // Case 3: is-binding on variant with Tracker payload.
    reset();
    {
        Option<Tracker> o = Some(Tracker(5));
        Tracker r = if o is Some(v) {
            report(3);
            v;
        } else {
            Tracker z = Tracker(99);
            z;
        };
        report(31);
    }
    report(32);

    // Case 4: move state merge with move-only type.
    reset();
    {
        Tracker a = Tracker(10);
        bool c = true;
        Tracker b = Tracker(20);
        Tracker r = if c {
            move a;
        } else {
            move b;
        };
        report(4);
    }
    report(41);

    // Case 5: assignment rhs to existing local replaces value.
    reset();
    {
        Tracker dst = Tracker(100);
        dst = if true {
            Tracker x = Tracker(200);
            x;
        } else {
            Tracker y = Tracker(300);
            y;
        };
        report(5);
    }
    report(51);

    // Case 6: return inside branch with caller frame.
    reset();
    report(6);

    return 0;
}

