unit enum_underlying_ulong_next;

// An explicit ulong maximum has no representable implicit successor.
enum E : ulong { A = 18446744073709551615ul, B }

int main() { return 0; }
