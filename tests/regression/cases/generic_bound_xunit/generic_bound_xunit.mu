unit generic_bound_xunit;

use constrain.order;
use cstd.stdio;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Val[] xs = [ Val(7), Val(2), Val(9), Val(4) ];
        Val best = smallest<Val>(xs);
        if best.n != 2 {
            puts(c"bound");
            return 1;
        }
        printf(c"%d\n", best.n);
    }
    return 0;
}