// A `#if` condition must be a bool.
unit if_not_bool;
use std.comptime;

#if target_os {
}

int main() { return 0; }
