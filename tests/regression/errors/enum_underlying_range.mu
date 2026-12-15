unit enum_underlying_range;

// The explicit variant value must fit the underlying type (S03.3.R01).
enum E : byte { A = 256 }

int main() { return 0; }
