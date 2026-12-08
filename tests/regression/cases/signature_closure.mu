unit signature_closure;

use cstd.inttypes;

int main() {
    // SAFETY: imaxabs contract.
    unsafe {
        intmax_t x = imaxabs(-3 as long);
        if x != 3 { return 1; }
    }
    return 0;
}