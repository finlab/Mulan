unit smoke;

use cstd.defs;
use cstd.stdio;
use cstd.stdlib;
use cstd.string;

int main() {
    // SAFETY: the smoke test follows the C contracts of stdio/stdlib/string.
    unsafe {
        FILE* f = fopen(c"nul", c"w");
        if f == null { return 1; }
        fprintf(f, c"%s %d\n", c"hello", 42);
        fclose(f);

        char* p = malloc(16) as char*;
        if p == null { return 2; }
        memset(p as void*, 0, 16);
        strcpy(p, c"abc");
        if strlen(p) != 3 { return 3; }
        free(p as void*);

        printf(c"%s\n", c"ok");
    }
    return 0;
}