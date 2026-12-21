unit for_in_body_scope;

use cstd.stdio;

// Each for-in body is a lexical block: body locals do not leak into the enclosing scope, may
// shadow outer names, and may reuse a name in a sibling loop.
int main() {
    int outer = 1;
    int[] values = [1, 2, 3];
    int total = 0;
    int shadow_count = 0;
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        for x in values {
            int outer = x + 10;
            int scratch = x;
            total += outer + scratch;
            if outer != 1 {
                shadow_count += 1;
            }
        }
        for x in values {
            int scratch = x * 2;
            total += scratch;
        }
        for k in 0..3 {
            int scratch = k as int;
            total += scratch;
        }
        for x in values {
            for y in values {
                int pair = x * 10 + y;
                total += pair;
            }
        }
        printf(c"total=%d shadow=%d\n", total, shadow_count);
        if shadow_count != 3 {
            return 1;
        }
        if total != 255 {
            return 2;
        }
    }
    return 0;
}
