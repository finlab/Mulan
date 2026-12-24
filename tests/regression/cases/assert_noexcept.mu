unit assert_noexcept;

use std.debug;

void check() noexcept {
    assert(false);
}

int main() {
    try {
        check();
    } catch (AssertionException error) {
        return 0;
    }
    return 1;
}