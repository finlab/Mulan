unit unit_init_parallel;

int work() {
    int[2] r = para {
        { 1 }
        { 2 }
    };
    return r[0] + r[1];
}

unsafe int started = work();

int main() { return 0; }
