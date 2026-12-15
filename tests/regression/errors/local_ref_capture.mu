unit local_ref_capture;

int main() {
    int a = 1;
    ref int r = a;
    auto f = lambda [r] () => r;
    return f();
}
