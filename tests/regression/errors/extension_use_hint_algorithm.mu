// extension_use_hint_algorithm — a cursor terminal method from std.algorithm without that
// import points at the missing use (same hint as std.cursors' chain methods).
unit extension_use_hint_algorithm;

use std.vector;

int main() {
    Vector<int> v = [1, 2];
    isize n = v.items().count();
    return n as int - 2;
}
