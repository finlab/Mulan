unit int_suffix;

// C-style integer suffixes fix the literal's type: `u` = uint, `l` = long, `ul` = ulong. The `ul`
// form allows the full unsigned 64-bit range, which an unsuffixed literal cannot express.

use cstd.stdio;

int main() {
    ulong a = 18446744073709551615ul;
    uint b = 4294967295u;
    long c = 9223372036854775807l;
    ulong d = 0xFFul;
    ulong e = 7UL;
    // SAFETY: printf reads only a literal format and integers.
    unsafe {
        printf(c"%llu %u %lld %llu %llu\n", a, b, c, d, e);
    }
    bool ok = a == 18446744073709551615ul and b == 4294967295u and c > 0 and
              d == 255ul and e == 7ul;
    return if ok { 0 } else { 1 };
}
