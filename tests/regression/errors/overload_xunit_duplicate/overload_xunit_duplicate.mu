unit overload_xunit_duplicate;

use xone.api;
use xtwo.api;

// Visible declarations from different units may overload, but an identical signature is
// still one declaration too many.

int main() {
    return dup(1);
}
