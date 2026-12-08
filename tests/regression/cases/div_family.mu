unit div_family;

use cstd.defs;
use cstd.stdlib;
use cstd.inttypes;

int main() {
    // SAFETY: div family contracts.
    unsafe {
        div_t a = div(7, 2);
        if a.quot != 3 or a.rem != 1 { return 1; }
        ldiv_t b = ldiv(9, 4);
        if b.quot != 2 or b.rem != 1 { return 2; }
        lldiv_t c = lldiv(11, 5);
        if c.quot != 2 or c.rem != 1 { return 3; }
        imaxdiv_t d = imaxdiv(13, 6);
        if d.quot != 2 or d.rem != 1 { return 4; }
    }
    return 0;
}