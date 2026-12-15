use cstd.stdlib;
use cstd.string;
use cstd.math;

int main() {
    // SAFETY: checked for null, filled from a live array, freed once, never used after.
    unsafe {
        int* buffer = malloc(64) as int*;
        if buffer == null { return 1; }
        memset(buffer as void*, 0, 64);
        int[4] source = [1, 2, 3, 4];
        memcpy(buffer as void*, (source as int*) as void*, 16);
        if buffer[2] != 3 { return 2; }
        if strlen(c"hello") != 5 { return 3; }
        if sqrt(81.0) != 9.0 { return 4; }
        free(buffer as void*);
    }
    return 0;
}