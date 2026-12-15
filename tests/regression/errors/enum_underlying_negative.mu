unit enum_underlying_negative;

// Unsigned underlying types reject negative variant values.
enum E : uint { A = -1 }

int main() { return 0; }
