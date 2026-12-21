unit issue433_option_nocopy;

use cstd.stdio;
use std.option;

unsafe int live;

nocopy struct Owned {
    int v;
    Owned(int x) {
        v = x;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    Owned(move Owned other) {
        v = other.v;
        other.v = -1;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    ~Owned() {
        // SAFETY: single-threaded test counter.
        unsafe { live -= 1; }
    }
    void operator=(move Owned other) { v = other.v; other.v = -1; }
}

int classify(const ref Option<Owned> f) {
    match f {
        Some(_): { return 1; }
        None: { return 0; }
    }
    return -1;
}

int main() {
    // SAFETY: the test owns its counter and stdout.
    unsafe {
        {
            Option<Owned> present = Some(Owned(3));
            if not present.is_some() or present.is_none() { return 1; }
            if classify(present) != 1 { return 2; }
            Option<Owned> absent = None;
            if absent.is_some() or not absent.is_none() { return 3; }
            if classify(absent) != 0 { return 4; }

            Option<Owned> kept = (move present).filter(
                lambda (const ref Owned o) => o.v > 2);
            if not kept.is_some() { return 5; }
            if (move kept).unwrap().v != 3 { return 6; }

            Option<Owned> gone = (move absent).filter(
                lambda (const ref Owned o) => o.v > 2);
            if gone.is_some() { return 7; }

            Option<Owned> base = Some(Owned(4));
            Option<Owned> mapped = (move base).map(
                lambda (Owned o) => { o.v += 1; return move o; });
            if (move mapped).unwrap().v != 5 { return 8; }

            Option<Owned> empty = None;
            Option<Owned> fallback = (move empty).or_else(
                lambda () => Some(Owned(9)));
            if (move fallback).unwrap().v != 9 { return 9; }

            Option<Owned> probe = Some(Owned(5));
            if not (move probe).is_some_and(lambda (const ref Owned o) => o.v == 5) {
                return 10;
            }
        }
        if live != 0 { return 11; }
        puts(c"option nocopy methods ok");
    }
    return 0;
}
