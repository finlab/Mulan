unit cstd_const_args;

use cstd.stdio;
use cstd.string;

int main() {
    const char* text = c"const-ok";
    const char* needle = c"ok";
    // SAFETY: follows the C library contracts; stdout is only used for the test output.
    unsafe {
        if strlen(text) != 8 { return 1; }
        if strcmp(text, c"const-ok") != 0 { return 2; }
        char* hit = strstr(text, needle);
        if hit == null { return 3; }
        puts(text);
        printf(c"%s:%d\n", text, 7);
    }
    return 0;
}
