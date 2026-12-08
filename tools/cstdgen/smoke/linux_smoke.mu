unit linux_smoke;

use cstd.defs;
use cstd.stdio;
use cstd.stdlib;
use cstd.string;
use cstd.math;
use cstd.time;
use cstd.errno;
use cstd.limits;
use cstd.stdint;
use cstd.floats;

int main() {
    // SAFETY: the smoke test follows the C contracts of stdio/stdlib/string.
    unsafe {
        FILE* f = fopen(c"/dev/null", c"w");
        if f == null { return 1; }
        fprintf(f, c"%s %d\n", c"hello", 42);
        fclose(f);

        char* p = malloc(16) as char*;
        if p == null { return 2; }
        memset(p as void*, 0, 16);
        strcpy(p, c"abc");
        if strlen(p) != 3 { return 3; }
        free(p as void*);

        double d = sqrt(4.0);
        if d != 2.0 { return 4; }
        time_t t = time(null);
        if t == 0 { return 5; }

        int edom = EDOM;
        int* e = errno_ptr();
        *e = edom;
        if *e != edom { return 6; }

        size_t size_max = SIZE_MAX;
        if size_max == 0 { return 7; }
        int64_t big = INT64_MAX;
        if big <= 0 { return 8; }

        printf(c"linux cstd ok\n");
    }
    return 0;
}