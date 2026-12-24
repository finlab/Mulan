unit uncaught_unmatched_catch;

int main() {
    try {
        throw ArithmeticException();
    } catch (KeyException e) {
        return 1;
    }
    return 0;
}
