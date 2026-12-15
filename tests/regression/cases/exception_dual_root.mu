unit exception_dual_root;

const class Boom : Exception {
    Boom() { }
}

int main() {
    // SAFETY: the test deliberately throws.
    unsafe {
        try {
            throw new Boom();
        } catch (Error error) {
            // Error and Exception are sibling roots: an Exception value must not match here.
            return 1;
        } catch (Exception error) {
            return 0;
        }
    }
    return 2;
}
