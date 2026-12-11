// `#error` in a live arm is a compile error.
unit if_error_directive;
use std.comptime;

#if target_pointer_bits > 0 {
#error "this platform is not supported"
}

int main() { return 0; }
