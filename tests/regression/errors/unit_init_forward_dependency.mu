unit unit_init_forward_dependency;

unsafe int first = read_later() + 1;

int read_later() {
    // SAFETY: the test driver owns the global.
    unsafe { return second; }
}

int init_second() { return 1; }

unsafe int second = init_second();

int main() { return 0; }
