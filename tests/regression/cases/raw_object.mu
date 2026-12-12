unit raw_object;

use std.mem;
use cstd.stdio;

unsafe int live;

struct S {
    int x;
    S() {
        // SAFETY: the test owns this counter.
        unsafe { live += 1; }
        x = 1;
    }
    S(int v) {
        // SAFETY: the test owns this counter.
        unsafe { live += 1; }
        x = v;
    }
    S(const ref S o) {
        // SAFETY: the test owns this counter.
        unsafe { live += 1; }
        x = o.x;
    }
    S(move S o) {
        // SAFETY: the test owns this counter.
        unsafe { live += 1; }
        x = o.x;
    }
    void operator=(const ref S o) { x = o.x; }
    void operator=(move S o) { x = o.x; }
    ~S() {
        // SAFETY: the test owns this counter.
        unsafe { live -= 1; }
    }
}

int main() {
    // SAFETY: the test owns the raw storage and counters.
    unsafe {
        int before = live;

        S* one = alloc_object<S>();
        if one == null { return 1; }
        construct_at<S>(one, S(7));
        if one->x != 7 { return 2; }
        destroy_at<S>(one);
        free_object<S>(one);

        S* two = alloc_object_array<S>(2);
        if two == null { return 3; }
        construct_at<S>(two);
        construct_at<S>(two + 1, S(9));
        if two->x != 1 or two[1].x != 9 { return 4; }
        destroy_at<S>(two + 1);
        destroy_at<S>(two);
        free_object_array<S>(two, 2);

        S* three = new_object_array<S>(3);
        if three == null { return 5; }
        if three[2].x != 1 { return 6; }
        delete_object_array<S>(three, 3);

        S* block = new_object<S[2]>() as S*;
        if block == null { return 7; }
        if block[0].x != 1 or block[1].x != 1 { return 8; }
        delete_object<S[2]>(block as S[2]*);

        String* text = new_object<String>();
        if text == null { return 9; }
        if text->length() != 0 { return 10; }
        delete_object<String>(text);

        if live != before { printf(c"raw object live %d\n", live); return 11; }
        puts(c"raw object ok");
    }
    return 0;
}
