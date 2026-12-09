unit overload_xunit;

use xone.api;
use xtwo.api;

// Visible declarations from different units form one overload set, and qualified calls
// resolve overloads inside the named unit (S06.3.R01).

int main() {
    if (classify(1) != 1) { return 1; }
    if (classify(true) != 3) { return 2; }
    if (xone.api.classify(true) != 3) { return 3; }
    if (xtwo.api.classify(1, 2) != 5) { return 4; }
    return 0;
}
