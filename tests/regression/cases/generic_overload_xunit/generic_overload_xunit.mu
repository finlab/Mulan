unit generic_overload_xunit;

use ga.api;
use gb.api;

// Same-name generic functions from different units form an overload set; the call is
// resolved by which parameter shape the argument type instantiates (S06.3.R01).

int main() {
    Pair<int> pair = { 1, 2 };
    Trio<bool> trio = { true, false, true };
    if (first(pair) != 1) { return 1; }
    if (first(trio) != true) { return 2; }
    return 0;
}
