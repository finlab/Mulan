unit exception_handler_throw;

const class First : Exception {
    First() { }
}

const class Second : Exception {
    Second() { }
}

int main() {
    // SAFETY: the test deliberately throws.
    unsafe {
        try {
            try {
                throw new First();
            } catch (First first) {
                // The handler abandons the first exception and raises a new one.
                throw new Second();
            }
        } catch (Second second) {
            return 0;
        }
    }
    return 1;
}
