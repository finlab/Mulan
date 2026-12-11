// A dead arm is still syntax-checked (18 S18.4.R04.1).
unit if_dead_syntax;

use std.comptime;

int main() {
#if target_os == TargetOS.Windows and target_os == TargetOS.Linux {
    int x = 1
}
    return 0;
}
