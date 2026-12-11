// A directive sees only the `use`s written before it.
unit if_before_use_comptime;

#if target_os == TargetOS.Windows {
    extern int puts(const char* s);
}

use std.comptime;

int main() { return 0; }
