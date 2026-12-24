unit export_catch_boundary;

use cstd.stdio;

unsafe int caught;

const class Err : Error {
    public const int code;
    Err(int c) : code(c) { }
}

export void exp_both() {
    try {
        throw new Err(1);
    } catch (Error e) {
        // SAFETY: test-driver counter owned by this unit.
        unsafe { caught += 1; }
    } catch (Exception e2) {
        // SAFETY: test-driver counter owned by this unit.
        unsafe { caught += 10; }
    }
}

int main() {
    exp_both();
    // SAFETY: test-driver counter and C stdio output.
    unsafe {
        if caught != 1 { return 1; }
        puts(c"export catch boundary ok");
    }
    return 0;
}
