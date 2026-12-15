class C {
    int* live;
    int v;

    C(int* p, int x) { live = p; v = x; }
    ~C() {
        // SAFETY: live points at a live caller local
        unsafe { *live = *live + 1; }
    }
}

struct Holder {
    C item;
    int v;
}

class Keeper {
    Option<C> slot;

    Keeper(C c) { slot = Some(c); }
}

int destroyed(int* live) {
    // SAFETY: live points at a live caller local
    unsafe { return *live; }
}

void payload_init(int* live) {
    {
        C c = new C(live, 5);
        Option<C> o = Some(c);
    }
}

void payload_reset(int* live) {
    {
        C c = new C(live, 5);
        Option<C> o = Some(c);
        o = None;
    }
}

void payload_overwrite(int* live) {
    {
        C a = new C(live, 1);
        C b = new C(live, 2);
        Option<C> o = Some(a);
        a = null;
        // overwriting the active payload releases the old handle
        o = Some(b);
    }
}

void payload_nested(int* live) {
    {
        C c = new C(live, 7);
        Option<Option<C>> n = Some(Some(c));
        n = None;
    }
}

void payload_struct_field(int* live) {
    {
        C c = new C(live, 3);
        Holder h = Holder(c, 1);
    }
}

void payload_class_field(int* live) {
    {
        C c = new C(live, 4);
        Keeper k = new Keeper(c);
        k = null;
    }
}

void payload_static_array(int* live) {
    {
        C a = new C(live, 1);
        C b = new C(live, 2);
        C[2] arr = [a, b];
    }
}

int payload_match_binding(int* live) {
    {
        C c = new C(live, 6);
        Option<C> o = Some(c);
        match o {
            Some(x): {
                if x.v != 6 { return 1; }
            }
            None: { return 2; }
        }
    }
    return 0;
}

int main() {
    int live = 0;
    int before = 0;

    before = destroyed(&live);
    payload_init(&live);
    if destroyed(&live) - before != 1 { return 11; }

    before = destroyed(&live);
    payload_reset(&live);
    if destroyed(&live) - before != 1 { return 21; }

    before = destroyed(&live);
    payload_overwrite(&live);
    if destroyed(&live) - before != 2 { return 31; }

    before = destroyed(&live);
    payload_nested(&live);
    if destroyed(&live) - before != 1 { return 41; }

    before = destroyed(&live);
    payload_struct_field(&live);
    if destroyed(&live) - before != 1 { return 51; }

    before = destroyed(&live);
    payload_class_field(&live);
    if destroyed(&live) - before != 1 { return 61; }

    before = destroyed(&live);
    payload_static_array(&live);
    if destroyed(&live) - before != 2 { return 71; }

    before = destroyed(&live);
    if payload_match_binding(&live) != 0 { return 80; }
    if destroyed(&live) - before != 1 { return 81; }
    return 0;
}