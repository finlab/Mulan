unit use_relative;

use cstd.stdio;
use sub.p;
use pkg.sub.q;

int main() {
    // SAFETY: stdout only.
    unsafe { printf(c"%d %d\n", sub.p.get_p(), pkg.sub.q.get_q()); }
    return 0;
}
