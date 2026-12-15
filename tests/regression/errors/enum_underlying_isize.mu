unit enum_underlying_isize;

// Target-dependent widths cannot be enum underlying types.
enum E : isize { A }

int main() { return 0; }
