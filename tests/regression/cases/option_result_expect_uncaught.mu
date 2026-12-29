unit option_result_expect_uncaught;

use cstd.stdio;

int main() {
    Result<int, int> failed = Err(1);
    int value = failed.expect("boom");
    // SAFETY: unreachable after expect throws; printf is kept for the no-throw path.
    unsafe { printf(c"unreachable %d\n", value); }
    return 0;
}
