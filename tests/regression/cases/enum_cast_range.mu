// enum_cast_range — an integer cast to an enum must name a variant value; anything else
// raises TypeCastException (S03.3.R02.3).
unit enum_cast_range;

use cstd.stdio;

enum E {
    A,
    B = 3,
}

int main() {
    // SAFETY: prints markers only.
    unsafe {
        E ok = 3 as E;
        printf(c"ok=%d\n", ok as int);

        int caught = 0;
        try {
            E bad = 5 as E;
            printf(c"bad=%d\n", bad as int);
        } catch (TypeCastException e) {
            caught = 1;
        }
        printf(c"caught=%d\n", caught);
    }
    return 0;
}
