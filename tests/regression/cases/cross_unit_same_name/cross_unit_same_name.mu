unit cross_unit_same_name;

use cstd.stdio;
use a.util;
use b.util;

// Declarations in different units are separate scopes (S15.5.R01):
// - a current-unit declaration shadows imported same-signature functions;
// - different signatures from the current unit and imports form one overload set;
// - two imported same-signature functions stay ambiguous when both are visible (negative
//   case cross_unit_same_name_ambiguous), and unit qualifiers disambiguate.
int helper(int x) { return x + 100; }
int mix(long x) { return (x as int) + 100; }

int main() {
    if helper(2) != 102 { return 1; }              // local shadows a.util/b.util helper(int)
    if a.util.helper(2) != 3 { return 2; }         // qualified reaches the imported one
    if b.util.helper(2) != 12 { return 3; }
    if mix(2) != 3 { return 4; }                   // imported int exact beats local long
    if mix(2L) != 102 { return 5; }                // local long overload
    // SAFETY: the regression driver writes stdout through C stdio.
    unsafe { puts(c"cross_unit_same_name ok"); }
    return 0;
}
