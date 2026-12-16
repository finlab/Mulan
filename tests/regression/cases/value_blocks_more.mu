unit value_blocks_more;

variant Pick { Some int; None; }
struct S { int f; }

int ret_unsafe(int x) {
    // SAFETY: no unsafe operation; value-form return test only.
    return unsafe {
        const int t = x;
        t + 1
    };
}

int early(int x) {
    // SAFETY: no unsafe operation; early return test only.
    const int v = unsafe {
        if x < 0 { return -1; }
        x * 2
    };
    return v;
}

int main() {
    if ret_unsafe(4) != 5 { return 1; }
    if early(-1) != -1 { return 2; }
    if early(3) != 6 { return 3; }

    int v = 0;
    // SAFETY: no unsafe operation; early break test only.
    while true {
        // SAFETY: no unsafe operation; early break test only.
        const int x = unsafe {
            if v == 2 { break; }
            const int t = v;
            t + 1
        };
        v = x;
    }
    if v != 2 { return 4; }

    Pick p = Pick.Some(1);
    S s = match p {
        Pick.Some(n): ({ f = n + 4 });
        Pick.None: ({ f = 0 });
    };
    if s.f != 5 { return 5; }

    // Optional trailing semicolon applies to every block.
    int a = 0;
    if true { a = 1 }
    while false { a = 2 }
    for (int i = 0; i < 1; i++) { a += 1 }
    match p {
        Pick.Some(n): { a += n; }
        Pick.None: { }
    }
    switch_test(a);
    int[1] pr = para { { a } };
    if pr[0] != 3 { return 6; }

    return 0;
}

void switch_test(int a) {
    if a != 3 { }
}
