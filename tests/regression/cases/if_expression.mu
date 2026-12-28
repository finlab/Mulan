unit if_expression;

use cstd.stdio;

variant Pick {
    A int;
    B int;
}

class Reporter {
    public int id;
    Reporter(int v) { id = v; }
    ~Reporter() {
        // SAFETY: test counter.
        unsafe { released += 1; }
    }
}

unsafe int released = 0;

int released_count() {
    // SAFETY: test counter only.
    unsafe { return released; }
}

int pick(bool c, int a, int b) {
    return if c { a } else { b };
}

int branch_control(bool c) {
    int x = if c { return 1; } else { 2 };
    return x + 10;
}

int both_diverge(bool c) {
    return if c { return 5; } else { return 6; };
}

int multi_statement(bool c) {
    int x = if c {
        int t = 2;
        t + 3;
    } else {
        int u = 7;
        u * 2;
    };
    return x;
}

int assignment_rhs(bool c) {
    int x = 0;
    x = if c { 11 } else { 12 };
    return x;
}

int match_tail(Pick p) {
    return match p {
        Pick.A(v): if v > 0 { v + 1 } else { 0 }
        Pick.B(v): { if v > 0 { v + 2 } else { 1 } }
    };
}

int unsafe_tail(bool c) {
    // SAFETY: no unsafe operation is performed; this tests value-block tail parsing.
    return unsafe {
        if c { 13 } else { 14 }
    };
}

int match_arm_diverge(int x) {
    int y = if x > 0 {
        match x {
            1: return 20;
            else: return 21;
        }
    } else {
        3
    };
    return y;
}

// The branch only diverges via an exhaustive try/catch; never called in main.
int try_diverge(bool c) {
    int x = if c {
        try {
            return 30;
        } catch (Exception e) {
            throw new KeyException();
        }
    } else {
        31
    };
    return x;
}

// Infinite loops without reachable break count as diverging; never called.
int loop_diverge(bool c) {
    int x = if c {
        while true { }
    } else {
        1
    };
    return x;
}

// `for (;;)` without a reachable break also diverges; never called.
int for_diverge(bool c) {
    int x = if c {
        for (;;) { }
    } else {
        2
    };
    return x;
}

int break_branch(bool stop) {
    for i in 0..3 {
        int x = if stop { break; } else { i };
        if x == 2 { return 2; }
    }
    return 9;
}

int continue_branch(bool skip) {
    int sum = 0;
    for i in 0..3 {
        int x = if skip { continue; } else { i };
        sum += x;
    }
    return sum;
}

int chain(bool a, bool b) {
    return if a { 1 } else if b { 2 } else { 3 };
}

int all_diverge_local(bool c) {
    int x = if c { return 1; } else { return 2; };
}

int main() {
    int ok = 0;
    if pick(true, 1, 2) == 1 and pick(false, 1, 2) == 2 { ok += 1; }
    if branch_control(true) == 1 and branch_control(false) == 12 { ok += 1; }
    if both_diverge(true) == 5 and both_diverge(false) == 6 { ok += 1; }
    if multi_statement(true) == 5 and multi_statement(false) == 14 { ok += 1; }
    if assignment_rhs(true) == 11 and assignment_rhs(false) == 12 { ok += 1; }
    Pick pa = Pick.A(4);
    Pick pb = Pick.B(5);
    if match_tail(pa) == 5 and match_tail(pb) == 7 { ok += 1; }
    if unsafe_tail(true) == 13 and unsafe_tail(false) == 14 { ok += 1; }
    if match_arm_diverge(1) == 20 and match_arm_diverge(2) == 21 and
       match_arm_diverge(0) == 3 { ok += 1; }

    int[2] sections = para {
        { if true { 4 } else { 5 } }
        { if false { 6 } else { 7 } }
    };
    if sections[0] == 4 and sections[1] == 7 { ok += 1; }

    int[] per_item = para for i in 1..4 {
        if i == 1 { 10 } else if i == 2 { 20 } else { 30 }
    };
    if per_item.length() == 3 and per_item[0] == 10 and per_item[1] == 20 and
       per_item[2] == 30 { ok += 1; }

    {
        int r_id = 0;
        int saved = released_count();
        int selected = if true {
            Reporter r = new Reporter(9);
            r_id = r.id;
            r.id;
        } else {
            0
        };
        if released_count() == saved + 1 { ok += 1; }
        if selected == 9 and r_id == 9 { ok += 1; }
    }

    if break_branch(true) == 9 and break_branch(false) == 2 { ok += 1; }
    if continue_branch(true) == 0 and continue_branch(false) == 3 { ok += 1; }
    if chain(true, false) == 1 and chain(false, true) == 2 and
       chain(false, false) == 3 { ok += 1; }
    if all_diverge_local(true) == 1 and all_diverge_local(false) == 2 { ok += 1; }
    auto inferred = if true { int t = 4; t * 2; } else { int u = 1; u; };
    if inferred == 8 { ok += 1; }

    // SAFETY: test driver only writes to stdout.
    unsafe { printf(c"ok=%d\n", ok); }
    return 0;
}
