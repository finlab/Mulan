unit enum_underlying_long_next;

// Implicit increment past INT64_MAX has no representable next value.
enum E : long { A = 9223372036854775807, B }

int main() { return 0; }
