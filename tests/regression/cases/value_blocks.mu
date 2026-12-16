unit value_blocks;

variant Pick { Some int; None; }

int main() {
    int a = 0;
    {
        a = 3
    }
    if a != 3 { return 1; }

    int x = 4;
    // SAFETY: x is a live local and &x is non-null/aligned.
    const int y = unsafe {
        const int t = *(&x);
        t + 1
    };
    if y != 5 { return 2; }

    int z = 0;
    // SAFETY: x is live.
    z = unsafe {
        // SAFETY: x is live.
        x * 2;
    };
    if z != 8 { return 3; }

    // SAFETY: x is live.
    auto w = unsafe { x + 1 };
    if w != 5 { return 4; }

    Pick p = Pick.Some(3);
    int r = match p {
        Pick.Some(n): {
            const int doubled = n * 2;
            doubled
        }
        Pick.None: 0;
    };
    if r != 6 { return 5; }

    int r2 = 0;
    match p {
        Pick.Some(n): r2 = n;
        Pick.None: { r2 = 0; }
    }
    if r2 != 3 { return 6; }

    int base = 1;
    int[2] q = para {
        {
            const int t = base + 1;
            t * 2
        }
        {
            base + 4
        }
    };
    if q[0] + q[1] != 9 { return 7; }

    int[] seq = para for i in 0..3 {
        const int v = i as int;
        v + 1
    };
    if seq.length() != 3 { return 8; }
    if seq[0] + seq[1] + seq[2] != 6 { return 9; }

    return 0;
}
