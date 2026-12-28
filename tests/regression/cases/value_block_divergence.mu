unit value_block_divergence;

use cstd.stdio;

variant Pick { A int; B int; }

int catch_if_throw(bool c) {
    int caught = 0;
    try {
        int x = if c {
            if c { throw new IndexException(); } else { return 1; }
        } else {
            5
        };
    } catch (IndexException e) {
        caught += 1;
    }
    return caught;
}

int catch_match_block() {
    Pick p = Pick.A(1);
    int caught = 0;
    try {
        int r = match p {
            Pick.A(v): { if v > 0 { throw new KeyException(); } else { 0; } }
            Pick.B(v): { 1; }
        };
    } catch (KeyException e) {
        caught += 1;
    }
    return caught;
}

int catch_match_single() {
    Pick p = Pick.B(2);
    int caught = 0;
    try {
        int r = match p {
            Pick.A(v): v + 1;
            Pick.B(v): throw new KeyException();
        };
    } catch (KeyException e) {
        caught += 1;
    }
    return caught;
}

int catch_unsafe_diverges(bool c) {
    int caught = 0;
    try {
        // SAFETY: no unsafe operation is performed; only control-flow divergence.
        int x = unsafe {
            if c { throw new IndexException(); } else { throw new KeyException(); }
        };
    } catch (IndexException e) {
        caught += 1;
    } catch (KeyException e) {
        caught += 10;
    }
    return caught;
}

int catch_para_section(bool c) {
    int caught = 0;
    try {
        int[2] xs = para {
            { if c { throw new IndexException(); } else { 1; } }
            { 2; }
        };
    } catch (IndexException e) {
        caught += 1;
    }
    return caught;
}

int catch_para_for() {
    int caught = 0;
    try {
        int[] xs = para for i in 1..3 {
            throw new IndexException();
        };
    } catch (IndexException e) {
        caught += 1;
    }
    int[] empty = para for i in 1..1 {
        throw new IndexException();
    };
    if empty.length() != 0 { return 100; }
    return caught;
}

int main() {
    int ok = 0;
    if catch_if_throw(true) == 1 and catch_if_throw(false) == 0 { ok += 1; }
    if catch_match_block() == 1 { ok += 1; }
    if catch_match_single() == 1 { ok += 1; }
    if catch_unsafe_diverges(true) == 1 and catch_unsafe_diverges(false) == 10 { ok += 1; }
    if catch_para_section(true) == 1 and catch_para_section(false) == 0 { ok += 1; }
    if catch_para_for() == 1 { ok += 1; }
    // SAFETY: test driver only writes to stdout.
    unsafe { printf(c"ok=%d\n", ok); }
    return 0;
}
