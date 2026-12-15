unit enum_underlying_ulong;

// `ulong` needs evaluator support for values above INT64_MAX; deferred with #268.
enum E : ulong { A }

int main() { return 0; }
