unit array_default_unwind;

use cstd.stdio;

unsafe int alive;
unsafe int fail_at;

nocopy nomove struct S {
    S() {
        // SAFETY: test counter only.
        unsafe {
            if fail_at >= 0 and alive == fail_at { throw InvalidOperationException(); }
            alive += 1;
        }
    }
    ~S() {
        // SAFETY: test counter only.
        unsafe { alive -= 1; }
    }
}

void make() { S[3] a = []; }

int same_scope(int fail) {
    int caught = 0;
    // SAFETY: test counter only.
    unsafe { alive = 0; fail_at = fail; }
    try { S[3] a = []; } catch (InvalidOperationException e) { caught = 1; }
    int left = 0;
    // SAFETY: test counter only.
    unsafe { left = alive; alive = 0; fail_at = -1; }
    return if caught == 1 { left } else { -1 };
}

int across_function(int fail) {
    int caught = 0;
    // SAFETY: test counter only.
    unsafe { alive = 0; fail_at = fail; }
    try { make(); } catch (InvalidOperationException e) { caught = 1; }
    int left = 0;
    // SAFETY: test counter only.
    unsafe { left = alive; alive = 0; fail_at = -1; }
    return if caught == 1 { left } else { -1 };
}

int main() {
    int s0 = same_scope(0);
    int s1 = same_scope(1);
    int c0 = across_function(0);
    int c1 = across_function(1);
    // SAFETY: stdout only.
    unsafe {
        printf(c"same0=%d same1=%d cross0=%d cross1=%d\n", s0, s1, c0, c1);
    }
    return 0;
}
