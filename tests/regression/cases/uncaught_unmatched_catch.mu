unit uncaught_unmatched_catch;

int main() {
    try {
        throw ArithmeticError();
    } catch (Exception e) {
        return 1;
    }
    return 0;
}
