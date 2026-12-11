// A `use` in a live arm is resolved.
unit if_live_use;
use std.comptime;

#if target_pointer_bits > 0 {
    use nosuch.thing;
}

int main() { return 0; }
