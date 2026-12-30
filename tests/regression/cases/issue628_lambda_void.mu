unit issue628_lambda_void;

use cstd.stdio;

void noop() {
}

type V = () => void;

int main() {
    V g = lambda () => noop();
    g();
    // SAFETY: stdout.
    unsafe { printf(c"done\n"); }
    return 0;
}
