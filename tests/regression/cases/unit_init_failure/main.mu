unit main;

use cstd.stdio;
use ua;
use ub;

int main() {
    // SAFETY: the test driver owns stdout.
    unsafe { putchar('M'); putchar('\n'); }
    return 0;
}
