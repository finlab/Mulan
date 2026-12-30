unit issue627_variadic_error_arg;

use cstd.stdio;

int main() {
    // SAFETY: stdout only.
    unsafe { printf(c"%d\n", UnknownName); }
    // SAFETY: stdout only.
    unsafe { printf(c"%d\n", NoSuchType()); }
    return 0;
}
