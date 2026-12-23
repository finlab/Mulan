unit main;

use std.interfaces;

bool eq_tmp<T>(const ref T a) where T: IEqual {
    return a.equals(1 + 2);
}

int main() {
    int x = 3;
    if eq_tmp(x) { return 0; }
    return 1;
}
