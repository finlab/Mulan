unit enum_underlying_next_overflow;

// An implicit next value must also fit the underlying type.
enum E : byte { A = 255, B }

int main() { return 0; }
