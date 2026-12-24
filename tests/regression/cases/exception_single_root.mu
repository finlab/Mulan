unit exception_single_root;

interface AppException : Exception {}

const class Boom : AppException {
    Boom() { }
}

int main() {
    int caught = 0;
    // SAFETY: the test deliberately throws.
    unsafe {
        try {
            throw new Boom();
        } catch (AppException error) {
            caught += 1;
        } catch (Exception error) {
            return 1;
        }
        try {
            throw new ArithmeticException();
        } catch (AppException error) {
            return 2;
        } catch (Exception error) {
            caught += 2;
        }
    }
    if caught == 3 { return 0; }
    return 3;
}
