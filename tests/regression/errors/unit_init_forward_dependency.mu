unit unit_init_forward_dependency;

unsafe int first = read_later() + 1;

int read_later() {
    // SAFETY: the test driver owns the global.
    unsafe { return second; }
}

unsafe int second = 1;

int main() { return 0; }
