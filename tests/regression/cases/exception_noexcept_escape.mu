unit exception_noexcept_escape;

const class Err : Exception {
    Err() { }
}

// A noexcept function may throw as long as the exception does not escape it; this one lets
// it escape, so the boundary terminates.
void boundary() noexcept {
    // SAFETY: the test deliberately throws through the boundary.
    unsafe { throw new Err(); }
}

int main() {
    try {
        boundary();
    } catch (Err error) {
        return 0;
    }
    return 1;
}
