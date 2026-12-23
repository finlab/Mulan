// overload_expected_args — per-candidate expected typing for concrete overloads:
// an empty array literal binds only the array parameter and a short static-array literal
// does not count as an exact match for a longer fixed-length parameter.
unit overload_expected_args;

use cstd.stdio;

int pick(int[] xs) { return 1; }
int pick(int x) { return 2; }

int width(int[2] a) { return 2; }
int width(int[3] a) { return 3; }

int main() {
    if pick([]) != 1 { return 1; }
    if pick(3) != 2 { return 2; }
    if width([1, 2]) != 2 { return 3; }
    if width([1, 2, 3]) != 3 { return 4; }
    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"overload expected args ok"); }
    return 0;
}
