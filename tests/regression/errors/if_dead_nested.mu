// A dead arm nested inside a dead arm is checked too, with its ancestors forced.
unit if_dead_nested;

use std.comptime;

int main() {
#if target_os == TargetOS.Windows and target_os == TargetOS.Linux {
#if true {
    int x = 1
}
}
    return 0;
}
