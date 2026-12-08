unit consts;

use cstd.defs;
use cstd.stdio;
use cstd.stdlib;
use cstd.errno;
use cstd.limits;
use cstd.stdint;
use cstd.floats;
use cstd.locale;
use cstd.signal;
use cstd.fenv;
use cstd.time;

int main() {
    // SAFETY: constants and errno accessor follow the C library contracts.
    unsafe {
        // Copy cross-unit constants into locals first: direct comparison of a
        // foreign constant against a literal is a known compiler defect.
        int eof = EOF;
        if eof != -1 { return 1; }
        int seek_end = SEEK_END;
        if seek_end != 2 { return 2; }
        int exit_failure = EXIT_FAILURE;
        if exit_failure == 0 { return 3; }
        int rand_max = RAND_MAX;
        if rand_max < 32767 { return 4; }
        int int_max = INT_MAX;
        if int_max < 2147483647 { return 5; }
        size_t size_max = SIZE_MAX;
        if size_max == 0 { return 6; }
        wchar_t wchar_max = WCHAR_MAX;
        if wchar_max == 0 { return 7; }
        int edom = EDOM;
        if edom == 0 { return 8; }
        int lc_all = LC_ALL;
        if lc_all < 0 { return 9; }
        int sigint = SIGINT;
        if sigint <= 0 { return 10; }
        int fe_all = FE_ALL_EXCEPT;
        if fe_all == 0 { return 11; }
        int clocks = CLOCKS_PER_SEC;
        if clocks == 0 { return 12; }
        double dbl_max = DBL_MAX;
        if dbl_max < 1.0e308 { return 13; }
        int64_t x = INT64_MAX;
        if x <= 0 { return 14; }
        int* e = errno_ptr();
        *e = EDOM;
        if *e != edom { return 15; }
    }
    return 0;
}