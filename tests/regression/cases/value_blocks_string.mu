unit value_blocks_string;
variant Pick { Some int; None; }
int main() {
    String s = "hi";
    Pick p = Pick.Some(1);
    String t = match p {
        Pick.Some(n): {
            String tmp = s;
            tmp + "!"
        }
        Pick.None: "no";
    };
    if t != "hi!" { return 1; }
    // SAFETY: no unsafe operation; value-form smoke test only.
    String u = unsafe {
        String tmp = s;
        tmp + "?"
    };
    if u != "hi?" { return 2; }
    return 0;
}
