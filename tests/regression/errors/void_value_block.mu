unit void_value_block;

void do_nothing() { }

int main() {
    // SAFETY: probe for the missing-value diagnostic.
    int y = unsafe {
        // SAFETY: probe only calls a void function.
        do_nothing();
    };
    return y;
}
