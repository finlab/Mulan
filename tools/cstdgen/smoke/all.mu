unit all;

use cstd.defs;
use cstd.stdint;
use cstd.stdio;
use cstd.stdlib;
use cstd.string;
use cstd.math;
use cstd.time;
use cstd.ctype;
use cstd.locale;
use cstd.signal;
use cstd.wchar;
use cstd.wctype;
use cstd.fenv;
use cstd.inttypes;

int main() {
    // SAFETY: probes only; every C call follows its declared contract.
    unsafe {
        double d = sqrt(4.0);
        if d != 2.0 { return 1; }
        time_t t = time(null);
        if t == 0 { return 2; }
        int r = fegetround();
        if r < 0 { return 3; }
        intmax_t x = imaxabs(-3 as long);
        if x != 3 { return 4; }
        if iswalpha(65 as wint_t) == 0 { return 5; }
        wchar_t* w = null;
        if w != null { return 6; }
    }
    return 0;
}