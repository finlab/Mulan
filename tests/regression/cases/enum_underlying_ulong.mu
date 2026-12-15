unit enum_underlying_ulong;

use cstd.stdio;

struct Pair { int a; int b; }

const ulong UK = 18446744073709551615ul;

enum A { X = 1, Y = 3 }
enum B { Size = sizeof(Pair), Ref = A.X + A.Y, Nested = (A.X + 1) * 2 }
enum E : ulong {
    Zero = 0,
    Max = 18446744073709551615ul,
    FromConst = UK,
    Checked = (1ul << 63) + 2,
}

int main() {
    if B.Size as int != 8 { return 1; }
    if B.Ref as int != 4 { return 2; }
    if B.Nested as int != 4 { return 3; }
    if B.Size != 8 { return 4; }
    if (E.Max as ulong) != 18446744073709551615ul { return 5; }
    if (E.FromConst as ulong) != 18446744073709551615ul { return 6; }
    if (E.Checked as ulong) != 9223372036854775810ul { return 7; }
    if (E.Zero as ulong) != 0 { return 8; }
    if (E.Max == E.FromConst) { } else { return 9; }
    if (E.Max > E.Checked) { } else { return 10; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"enum ulong ok"); }
    return 0;
}
