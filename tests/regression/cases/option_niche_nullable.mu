unit option_niche_nullable;

use cstd.stdio;
use std.option;

type Fn = (int) => int;
type F = delegate (int) => int;

int inc(int x) { return x + 1; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int x = 7;
        int* p = &x;
        Option<int*> op = Option<int*>.Some(p);
        if sizeof(Option<int*>) as int != sizeof(int*) as int { return 1; }
        int* got = match op {
            Some(q): { q }
            None: { null }
        };
        if got != p { return 2; }
        Option<int*> on = Option<int*>.None;
        if not on.is_none() { return 3; }

        Option<Fn> ofn = Option<Fn>.Some(inc);
        if sizeof(Option<Fn>) as int != sizeof(Fn) as int { return 4; }
        int fr = match ofn {
            Some(f): { f(4) }
            None: { -1 }
        };
        if fr != 5 { return 5; }
        Option<Fn> onf = Option<Fn>.None;
        if not onf.is_none() { return 6; }

        Option<F> od = Option<F>.Some(lambda (int v) => v * 2);
        if sizeof(Option<F>) as int != sizeof(F) as int { return 7; }
        int dr = match od {
            Some(f): { f(4) }
            None: { -1 }
        };
        if dr != 8 { return 8; }
        Option<F> ond = Option<F>.None;
        if not ond.is_none() { return 9; }

        int[] arr = [1, 2];
        Option<int[]> oa = Option<int[]>.Some(arr);
        if sizeof(Option<int[]>) as int != sizeof(int[]) as int { return 10; }
        int alen = match oa {
            Some(a): { a.length() as int }
            None: { -1 }
        };
        if alen != 2 { return 11; }
        Option<int[]> ona = Option<int[]>.None;
        if not ona.is_none() { return 12; }

        bool threw = false;
        try {
            int* np = null;
            Option<int*> bad = Option<int*>.Some(np);
        } catch (NullReferenceException e) {
            threw = true;
        }
        if not threw { return 13; }

        puts(c"option niche nullable ok");
    }
    return 0;
}
