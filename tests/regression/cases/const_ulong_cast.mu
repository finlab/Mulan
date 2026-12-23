// const_ulong_cast.mu — integer `as` in a manifest constant wraps like the runtime cast
unit const_ulong_cast;

use cstd.stdio;

const ulong Full = 18446744073709551615ul;
const ulong SameAsUl = (18446744073709551615ul) as ulong;
const ulong HighBit = (9223372036854775808ul) as ulong;
const long WrappedSigned = (18446744073709551615ul) as long;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        printf(c"%llu %llu %llu %lld\n", SameAsUl, HighBit, Full, WrappedSigned);
    }
    return 0;
}
