// math_extern_shadow — a Mulan std.math wrapper shadows the same-named C extern in
// unqualified lookup; the extern stays reachable through its unit qualifier.
unit math_extern_shadow;

use cstd.math;
use cstd.stdio;
use std.math;

int main() {
    double a = sqrt(16.0);
    float b = sqrt(16.0f);
    double n = nan();
    if a != 4.0 or b != 4.0f or not is_nan(n) { return 1; }
    double raw = 0.0;
    // SAFETY: scalar libm call through the qualified C binding.
    unsafe { raw = cstd.math.sqrt(25.0); }
    if raw != 5.0 { return 2; }
    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"math extern shadow ok"); }
    return 0;
}
