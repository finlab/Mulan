unit value_blocks_tail;
variant Pick { Some int; None; }
int main() {
    Pick p = Pick.Some(4);
    // SAFETY: no unsafe operation; match-expression tail test only.
    const int x = unsafe {
        match p {
            Pick.Some(n): n + 1;
            Pick.None: 0;
        }
    };
    if x != 5 { return 1; }
    // SAFETY: no unsafe operation; para-expression tail test only.
    int[2] ys = unsafe {
        para {
            { x }
            { x + 1 }
        }
    };
    if ys[0] != 5 or ys[1] != 6 { return 2; }
    return 0;
}
