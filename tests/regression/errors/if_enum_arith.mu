// `#if` follows enum rules: arithmetic on enum values needs an explicit conversion.
unit if_enum_arith;
use std.comptime;

#if TargetOS.Windows + TargetOS.Linux == 1 {
int main() { return 0; }
}
#else {
int main() { return 0; }
}
