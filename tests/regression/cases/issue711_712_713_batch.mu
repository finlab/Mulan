unit issue711_712_713_batch;
use cstd.stdio;
struct B<T, N: isize> { public int x; public T[N] data; }
int full(ulong x) {
    return match x {
        0..=18446744073709551615: 1;
    };
}
int half(ulong x) {
    return match x {
        0..=18446744073709551614: 1;
        18446744073709551615: 2;
    };
}
int main() {
    B<long, 3> b = B<long, 3>();
    B<long, 4> c = B<long, 4>(x = 2, data = [1, 2, 3, 4]);
    if b.x != 0 { return 1; }
    if c.x != 2 { return 2; }
    if full(18446744073709551615ul) != 1 { return 3; }
    if half(18446744073709551615ul) != 2 { return 4; }
    if half(5ul) != 1 { return 5; }
    double mn = 0.0 - 9223372036854775808.0;
    float fmin = 0.0f - 2147483648.0f;
    // SAFETY: deliberate cast probes.
    unsafe {
        long d = mn as long;
        if d != -9223372036854775807L - 1L { return 6; }
        int y = fmin as int;
        if y != -2147483648 { return 7; }
        try {
            uint u = (0.0 - 0.9) as uint;
            if u != 0 { return 8; }
        } catch (ArithmeticException e) { return 9; }
        try {
            uint bad = (0.0 - 1.0) as uint;
            return 10;
        } catch (ArithmeticException e) { }
        puts(c"issue711-713 ok");
    }
    return 0;
}
