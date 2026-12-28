unit overload_xunit_duplicate;

use xone.api;
use xtwo.api;

// Same-signature declarations in different units are separate scopes; an unqualified call
// with both units imported is ambiguous (unit qualifiers disambiguate).

int main() {
    return dup(1);
}
