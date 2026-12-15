unit exception_break_in_catch;

const class Err : Exception {
    Err() { }
}

int main() {
    // SAFETY: the test deliberately throws.
    unsafe {
        int index = 0;
        while index < 3 {
            try {
                if index == 1 {
                    throw new Err();
                }
            } catch (Err error) {
                index = index + 10;
                break;
            }
            index = index + 1;
        }
        if index != 11 {
            return 1;
        }
        int other = 0;
        while other < 3 {
            try {
                if other == 1 {
                    throw new Err();
                }
            } catch (Err error) {
                other = other + 1;
                continue;
            }
            other = other + 1;
        }
        return other - 3;
    }
}
