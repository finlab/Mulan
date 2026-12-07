unit main;

use lib.types;

// A non-public imported type and an unknown unit-qualified name are directive errors.
#if sizeof(Hidden) == 4 {
    int hidden;
}

#if sizeof(nope.P) == 4 {
    int unknown_unit;
}

int main() { return 0; }