unit varargs_non_c_abi;
use cstd.stdio;
int main() {
    String s = "abc";
    // SAFETY: deliberately passes a non-C-ABI value to a variadic call.
    unsafe { printf(c"%d\n", s); }
    return 0;
}
