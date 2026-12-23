// short_circuit_pending — rvalue materialization inside an and/or RHS runs only when
// the left operand does not decide the result (S04.1.R02).
unit short_circuit_pending;

use cstd.stdio;
use std.deque;

unsafe int calls;

Option<int> maybe(int v) {
    // SAFETY: single-threaded test counter.
    unsafe { calls += 1; }
    return Some(v);
}

int main() {
    // or: the RHS rvalue receiver (last()) is materialized after the left operand runs.
    Deque<int> d = [1, 2, 3];
    if d.remove_at(2) != 3 or d.last().unwrap() != 2 { return 1; }
    if d.length() != 2 or d.last().unwrap() != 2 { return 2; }

    // and: the RHS is not evaluated at all when the left operand is false.
    Deque<int> e = new Deque<int>();
    if e.length() > 0 and e.last().unwrap() == 1 { return 3; }
    e.push_back(5);
    if not (e.length() > 0 and e.last().unwrap() == 5) { return 4; }

    // The RHS temporary is skipped entirely on the short path.
    // SAFETY: single-threaded test counter.
    unsafe { calls = 0; }
    if true or maybe(1).unwrap() == 1 { }
    if false and maybe(2).unwrap() == 2 { return 5; }
    int seen = 0;
    // SAFETY: single-threaded test counter.
    unsafe { seen = calls; }
    if seen != 0 { return 6; }
    if not (false or maybe(3).unwrap() == 3) { return 7; }
    // SAFETY: single-threaded test counter.
    unsafe { seen = calls; }
    if seen != 1 { return 8; }

    // Nested short-circuit operands keep their own guarded branches.
    Deque<int> n = [7, 8];
    if n.length() > 0 and (n.first().unwrap() == 7 or n.last().unwrap() == 9) { }
    if n.pop_front().unwrap() != 7 or n.first().unwrap() != 8 { return 9; }
    if n.length() != 1 or n.first().unwrap() != 8 { return 10; }

    // The RHS temporary is released on the taken path too (tracked element drop).
    Deque<int> t = [4, 5];
    if t.length() == 0 or t.last().unwrap() != 5 { return 11; }
    t.clear();
    if t.length() != 0 { return 12; }

    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"short circuit pending ok"); }
    return 0;
}
