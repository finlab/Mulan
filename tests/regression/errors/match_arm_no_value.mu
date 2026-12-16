unit match_arm_no_value;

variant Pick { Some int; None; }

int main() {
    Pick p = Pick.Some(1);
    int r = match p {
        Pick.Some(n): { n = 2; }
        Pick.None: { }
    };
    return r;
}
