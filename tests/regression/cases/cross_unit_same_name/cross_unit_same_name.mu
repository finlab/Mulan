unit cross_unit_same_name;

use cstd.stdio;
use a.util;
use b.util;

// Two units may declare the same-signature function (separate scopes, S15.5.R01);
// unqualified calls are ambiguous (see the negative case), unit qualifiers disambiguate.
int main() {
    if a.util.helper(2) != 3 { return 2; }
    if b.util.helper(2) != 12 { return 3; }
    // SAFETY: the regression driver writes stdout through C stdio.
    unsafe { puts(c"cross_unit_same_name ok"); }
    return 0;
}
