unit shared_throw_rejected;

shared class E : Exception {
private:
    int n;
public:
    E(int x) { n = x; }
}

int main() {
    // SAFETY: the test driver only allocates the exception object.
    unsafe {
        throw new E(1);
    }
    return 0;
}
