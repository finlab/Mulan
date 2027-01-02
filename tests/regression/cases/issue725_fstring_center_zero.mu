unit issue725_fstring_center_zero;
use cstd.stdio;
use std.string;
int main() {
    int n = 7;
    double d = 1.5;
    // SAFETY: print.
    unsafe {
        printf(c"%s|%s|%s|%s|%s|%s\n", f"{n:^05}".cstr(), f"{n:^08}".cstr(),
               f"{n:0^5}".cstr(), f"{n:0>5}".cstr(), f"{d:^08}".cstr(),
               f"{d:^08.2f}".cstr());
    }
    return 0;
}
